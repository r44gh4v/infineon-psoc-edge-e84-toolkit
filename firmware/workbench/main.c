/*******************************************************************************
* e84-shell: interactive control firmware for the PSOC Edge E84 AI Kit
*
* Runs on the CM33 non-secure core. Talks over the KitProg3 USB-UART
* (COM port, 115200 8N1 at boot; "baud" switches to 1000000/2000000
* at runtime with a confirm-or-revert handshake) using a tiny line protocol:
*   - you send a text command terminated by \n (or \r)
*   - every reply is ONE JSON line starting with '{'
* Humans can type commands in any serial terminal; programs (e84.py, the web
* dashboard) parse the JSON lines.
*
* Commands (type "help"):
*   help | info | ping
*   baud [<rate>|ok]           link speed: status / switch (then send "baud ok"
*                              at the new rate within 2 s, else back to 115200)
*   led <1|2> <0|1|t>          user LEDs (green LED1, blue LED2)
*   rgb <r> <g> <b>            RGB LED, each 0/1
*   btn                        user button SW1
*   read [all|imu|env|sht|dps|io|mic|radar|mag|compass]   one-shot sensor read
*   stream <hz>|off [what]     continuous JSON at 1..100 Hz
*   mag [init|cal start|cal stop|cal clear]   BMM350 magnetometer status/control
*   i2cscan                    scan the 1.8 V sensor I2C bus
*   i2cr <addr> <reg> <n>      raw I2C register read  (hex addr/reg)
*   i2cw <addr> <reg> <b..>    raw I2C register write (hex bytes)
*   echo <0|1>                 local echo of typed characters
*   reset                      software reset
*******************************************************************************/

#include "cybsp.h"
#include "retarget_io_init.h"
#include "mtb_hal_i2c.h"
#include "bmi270.h"
#include "xensiv_bgt60trxx_mtb.h"
#include "xensiv_bgt60trxx_platform.h"   /* platform SPI helpers used by radar_fifo_read() */
#include "radar_presence.h"
#include "mag.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "cy_wcm.h"
#include "mtb_hal_sdio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>

#define FW_NAME     "e84-shell"
#define FW_VERSION  "0.6.2-dev"

#define CM55_BOOT_WAIT_TIME_USEC    (10U)
#define CM55_APP_BOOT_ADDR          (CYMEM_CM33_0_m55_nvm_START + CYBSP_MCUBOOT_HEADER_SIZE)

#define I2C_TIMEOUT_MS   (10U)
#define ADDR_SHT40       (0x44U)
#define ADDR_DPS368      (0x77U)
#define ADDR_BMI270      (0x68U)

/* ------------------------------------------------------------------ time */
static volatile uint32_t g_ms = 0;
void vApplicationTickHook(void) { g_ms++; }
static uint32_t millis(void) { return g_ms; }

/* ------------------------------------------------------------------ I2C */
static mtb_hal_i2c_t            i2c;
static cy_stc_scb_i2c_context_t i2c_ctx;
static bool                     i2c_ok = false;

static void i2c_init(void)
{
    if (CY_SCB_I2C_SUCCESS != Cy_SCB_I2C_Init(CYBSP_I2C_CONTROLLER_HW,
                                              &CYBSP_I2C_CONTROLLER_config, &i2c_ctx)) { return; }
    Cy_SCB_I2C_Enable(CYBSP_I2C_CONTROLLER_HW);
    i2c_ok = (CY_RSLT_SUCCESS == mtb_hal_i2c_setup(&i2c, &CYBSP_I2C_CONTROLLER_hal_config, &i2c_ctx, NULL));
}

static bool i2c_write(uint8_t addr, const uint8_t *d, uint16_t n, bool stop)
{
    return CY_RSLT_SUCCESS == mtb_hal_i2c_controller_write(&i2c, addr, d, n, I2C_TIMEOUT_MS, stop);
}

static bool i2c_read(uint8_t addr, uint8_t *d, uint16_t n)
{
    return CY_RSLT_SUCCESS == mtb_hal_i2c_controller_read(&i2c, addr, d, n, I2C_TIMEOUT_MS, true);
}

static bool reg_read(uint8_t addr, uint8_t reg, uint8_t *d, uint16_t n)
{
    if (!i2c_write(addr, &reg, 1, false)) {
        (void)Cy_SCB_I2C_MasterSendStop(CYBSP_I2C_CONTROLLER_HW, I2C_TIMEOUT_MS, &i2c_ctx);
        return false;
    }
    return i2c_read(addr, d, n);
}

static bool reg_write(uint8_t addr, uint8_t reg, const uint8_t *d, uint16_t n)
{
    static uint8_t buf[260];
    if (n > sizeof(buf) - 1) { return false; }
    buf[0] = reg;
    memcpy(&buf[1], d, n);
    return i2c_write(addr, buf, (uint16_t)(n + 1), true);
}

static bool i2c_probe(uint8_t addr)
{
    /* Address-only write (START, addr+W, STOP): every device ACKs this,
       including the SHT40 which NACKs reads when no measurement is pending. */
    return i2c_write(addr, NULL, 0, true);
}

/* ------------------------------------------------------------------ SHT40 (non-blocking)
 * State machine: IDLE -> trigger 0xFD (high precision, max 8.3 ms) -> MEASURING(t_start) -> read 6 bytes
 * once >= SHT_MEAS_MS have passed -> cached T/RH with a timestamp. Streams report the cache and trigger the
 * next measurement, so a sample never waits 10 ms. While a measurement is pending the SHT40 NACKs its
 * address, so every other access to the bus (info's probe, i2cscan, i2cr/i2cw) first calls sht40_settle(). */
#define SHT_MEAS_MS     (10u)     /* wait before reading the result */
#define SHT_GIVEUP_MS   (50u)     /* a result that still NACKs after this is dropped */
#define SHT_STALE_MS    (2000u)   /* streams report null instead of an older cached value */
static struct { bool pending, valid; uint32_t t_start, t_ms, errors; float t, rh; } sht;

static bool sht40_trigger(void)
{
    uint8_t cmd = 0xFD;   /* measure T+RH, high precision */
    if (!i2c_write(ADDR_SHT40, &cmd, 1, true)) { sht.valid = false; sht.errors++; return false; }
    sht.pending = true;
    sht.t_start = millis();
    return true;
}

/* Collect a pending result once it is ready. Never blocks. */
static void sht40_poll(void)
{
    if (!sht.pending) { return; }
    uint32_t el = millis() - sht.t_start;
    if (el < SHT_MEAS_MS) { return; }
    uint8_t d[6];
    if (i2c_read(ADDR_SHT40, d, 6)) {
        uint16_t rt = (uint16_t)((d[0] << 8) | d[1]);
        uint16_t rr = (uint16_t)((d[3] << 8) | d[4]);
        sht.t  = -45.0f + 175.0f * (float)rt / 65535.0f;
        sht.rh = -6.0f + 125.0f * (float)rr / 65535.0f;
        if (sht.rh < 0.0f) { sht.rh = 0.0f; }
        if (sht.rh > 100.0f) { sht.rh = 100.0f; }
        sht.valid = true;
        sht.t_ms = millis();
        sht.pending = false;
    } else if (el >= SHT_GIVEUP_MS) {
        sht.pending = false;
        sht.valid = false;
        sht.errors++;
    }
}

/* Finish (or give up on) a pending measurement. Blocks at most ~SHT_GIVEUP_MS, normally <= 10 ms. */
static void sht40_settle(void)
{
    while (sht.pending) {
        sht40_poll();
        if (sht.pending) { Cy_SysLib_Delay(1u); }
    }
}

/* One-shot reads: a fresh measurement (waits <= ~10 ms; reuses one that is already running). */
static bool sht40_fresh(void)
{
    if (!sht.pending && !sht40_trigger()) { return false; }
    sht40_settle();
    return sht.valid;
}

/* Streams: collect a finished result, start the next one, report the cache (never waits). */
static bool sht40_stream(void)
{
    sht40_poll();
    if (!sht.pending) { (void)sht40_trigger(); }
    return sht.valid && ((millis() - sht.t_ms) < SHT_STALE_MS);
}

/* ------------------------------------------------------------------ DPS368 */
static struct { bool ok; int32_t c0, c1, c00, c10, c01, c11, c20, c21, c30; } dps;
#define DPS_KP  (7864320.0f)   /* 8x pressure oversampling */
#define DPS_KT  (524288.0f)    /* 1x temperature oversampling */

static int32_t sext(uint32_t v, int bits) { return (v & (1u << (bits - 1))) ? (int32_t)(v - (1u << bits)) : (int32_t)v; }

static bool dps368_init(void)
{
    uint8_t v = 0, c[18];
    uint32_t t0 = millis();
    do {   /* wait for coefficients + sensor ready */
        if (!reg_read(ADDR_DPS368, 0x08, &v, 1)) { return false; }
    } while (((v & 0xC0) != 0xC0) && (millis() - t0 < 100));
    if (!reg_read(ADDR_DPS368, 0x10, c, 18)) { return false; }
    dps.c0  = sext(((uint32_t)c[0] << 4) | (c[1] >> 4), 12);
    dps.c1  = sext(((uint32_t)(c[1] & 0x0F) << 8) | c[2], 12);
    dps.c00 = sext(((uint32_t)c[3] << 12) | ((uint32_t)c[4] << 4) | (c[5] >> 4), 20);
    dps.c10 = sext(((uint32_t)(c[5] & 0x0F) << 16) | ((uint32_t)c[6] << 8) | c[7], 20);
    dps.c01 = sext(((uint32_t)c[8] << 8) | c[9], 16);
    dps.c11 = sext(((uint32_t)c[10] << 8) | c[11], 16);
    dps.c20 = sext(((uint32_t)c[12] << 8) | c[13], 16);
    dps.c21 = sext(((uint32_t)c[14] << 8) | c[15], 16);
    dps.c30 = sext(((uint32_t)c[16] << 8) | c[17], 16);
    uint8_t src = 0;
    if (!reg_read(ADDR_DPS368, 0x28, &src, 1)) { return false; }
    uint8_t prs_cfg = 0x23;                              /* 4 meas/s, 8x oversampling */
    uint8_t tmp_cfg = (uint8_t)((src & 0x80) | 0x20);    /* coef T-sensor, 4 meas/s, 1x */
    uint8_t cfg     = 0x00;                              /* no result shift needed for <=8x */
    uint8_t meas    = 0x07;                              /* continuous P + T */
    dps.ok = reg_write(ADDR_DPS368, 0x06, &prs_cfg, 1) && reg_write(ADDR_DPS368, 0x07, &tmp_cfg, 1) &&
             reg_write(ADDR_DPS368, 0x09, &cfg, 1)     && reg_write(ADDR_DPS368, 0x08, &meas, 1);
    return dps.ok;
}

static bool dps368_read(float *pa, float *t)
{
    uint8_t d[6];
    if (!dps.ok || !reg_read(ADDR_DPS368, 0x00, d, 6)) { return false; }
    float praw = (float)sext(((uint32_t)d[0] << 16) | ((uint32_t)d[1] << 8) | d[2], 24) / DPS_KP;
    float traw = (float)sext(((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 8) | d[5], 24) / DPS_KT;
    *t  = (float)dps.c0 * 0.5f + (float)dps.c1 * traw;
    *pa = (float)dps.c00 + praw * ((float)dps.c10 + praw * ((float)dps.c20 + praw * (float)dps.c30))
        + traw * (float)dps.c01 + traw * praw * ((float)dps.c11 + praw * (float)dps.c21);
    return true;
}

/* ------------------------------------------------------------------ BMI270 */
static struct bmi2_dev bmi;
static bool bmi_ok = false;
static uint8_t bmi_addr = ADDR_BMI270;

static int8_t bmi_rd(uint8_t reg, uint8_t *d, uint32_t n, void *p)       { (void)p; return reg_read(bmi_addr, reg, d, (uint16_t)n) ? 0 : -1; }
static int8_t bmi_wr(uint8_t reg, const uint8_t *d, uint32_t n, void *p) { (void)p; return reg_write(bmi_addr, reg, d, (uint16_t)n) ? 0 : -1; }
static void bmi_delay(uint32_t us, void *p)
{
    (void)p;
    if (us >= 1000u) { Cy_SysLib_Delay(us / 1000u); us %= 1000u; }
    if (us) { Cy_SysLib_DelayUs((uint16_t)us); }
}

static bool bmi270_setup(void)
{
    bmi.intf = BMI2_I2C_INTF;
    bmi.read = bmi_rd;
    bmi.write = bmi_wr;
    bmi.delay_us = bmi_delay;
    bmi.intf_ptr = &bmi_addr;
    bmi.read_write_len = 128;
    bmi.config_file_ptr = NULL;
    if (BMI2_OK != bmi270_init(&bmi)) { return false; }

    struct bmi2_sens_config cfg[2];
    cfg[0].type = BMI2_ACCEL;
    cfg[1].type = BMI2_GYRO;
    if (BMI2_OK != bmi2_get_sensor_config(cfg, 2, &bmi)) { return false; }
    cfg[0].cfg.acc.odr = BMI2_ACC_ODR_100HZ;
    cfg[0].cfg.acc.range = BMI2_ACC_RANGE_4G;
    cfg[0].cfg.acc.bwp = BMI2_ACC_NORMAL_AVG4;
    cfg[0].cfg.acc.filter_perf = BMI2_PERF_OPT_MODE;
    cfg[1].cfg.gyr.odr = BMI2_GYR_ODR_100HZ;
    cfg[1].cfg.gyr.range = BMI2_GYR_RANGE_2000;
    cfg[1].cfg.gyr.bwp = BMI2_GYR_NORMAL_MODE;
    cfg[1].cfg.gyr.noise_perf = BMI2_POWER_OPT_MODE;
    cfg[1].cfg.gyr.filter_perf = BMI2_PERF_OPT_MODE;
    if (BMI2_OK != bmi2_set_sensor_config(cfg, 2, &bmi)) { return false; }
    uint8_t list[2] = { BMI2_ACCEL, BMI2_GYRO };
    return BMI2_OK == bmi2_sensor_enable(list, 2, &bmi);
}

static bool bmi270_read(float a[3], float g[3])
{
    struct bmi2_sens_data s;
    memset(&s, 0, sizeof(s));
    if (!bmi_ok || BMI2_OK != bmi2_get_sensor_data(&s, &bmi)) { return false; }
    const float ka = 4.0f * 9.80665f / 32768.0f;   /* m/s^2 per LSB at +-4 g */
    const float kg = 2000.0f / 32768.0f;           /* deg/s per LSB at +-2000 dps */
    a[0] = s.acc.x * ka; a[1] = s.acc.y * ka; a[2] = s.acc.z * ka;
    g[0] = s.gyr.x * kg; g[1] = s.gyr.y * kg; g[2] = s.gyr.z * kg;
    return true;
}

/* ------------------------------------------------------------------ LEDs / button */
static bool led_state[2];
static bool rgb_state[3];

static void led_set(int n, int v)   /* v: 0 off, 1 on, 2 toggle */
{
    GPIO_PRT_Type *port = (n == 1) ? CYBSP_USER_LED1_PORT : CYBSP_USER_LED2_PORT;
    uint32_t pin = (n == 1) ? CYBSP_USER_LED1_PIN : CYBSP_USER_LED2_PIN;
    bool on = (v == 2) ? !led_state[n - 1] : (v != 0);
    led_state[n - 1] = on;
    Cy_GPIO_Write(port, pin, on ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
}

static void rgb_set(bool r, bool g, bool b)
{
    rgb_state[0] = r; rgb_state[1] = g; rgb_state[2] = b;
    Cy_GPIO_Write(CYBSP_LED_RGB_RED_PORT,   CYBSP_LED_RGB_RED_PIN,   r ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
    Cy_GPIO_Write(CYBSP_LED_RGB_GREEN_PORT, CYBSP_LED_RGB_GREEN_PIN, g ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
    Cy_GPIO_Write(CYBSP_LED_RGB_BLUE_PORT,  CYBSP_LED_RGB_BLUE_PIN,  b ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
}

static int btn_pressed(void) { return Cy_GPIO_Read(CYBSP_USER_BTN_PORT, CYBSP_USER_BTN_PIN) == CYBSP_BTN_PRESSED; }

/* ------------------------------------------------------------------ PDM microphones (2 ch, 16 kHz, 16-bit)
 * The ISR drains the hardware FIFO and accumulates level statistics; readers take a snapshot and reset.     */
#define MIC_CH_L   (2U)
#define MIC_CH_R   (3U)
#define MIC_FS     (16000U)
typedef struct { uint64_t sumsq; uint32_t n, peak, zc; int16_t last; } mic_acc_t;
static volatile mic_acc_t mic_acc[2];
static volatile uint32_t mic_overflows = 0;
static bool mic_ok = false;

static void mic_drain(uint8_t ch, volatile mic_acc_t *a)
{
    uint8_t cnt = Cy_PDM_PCM_Channel_GetNumInFifo(CYBSP_PDM_HW, ch);
    while (cnt--) {
        int16_t s = (int16_t)Cy_PDM_PCM_Channel_ReadFifo(CYBSP_PDM_HW, ch);
        int32_t v = s;
        a->sumsq += (uint64_t)(v * v);
        uint32_t m = (uint32_t)(v < 0 ? -v : v);
        if (m > a->peak) { a->peak = m; }
        if ((s >= 0) != (a->last >= 0)) { a->zc++; }
        a->last = s;
        a->n++;
    }
}

static void mic_isr(void)
{
    uint32_t st = Cy_PDM_PCM_Channel_GetInterruptStatusMasked(CYBSP_PDM_HW, MIC_CH_L);
    if (st & CY_PDM_PCM_INTR_RX_OVERFLOW) { mic_overflows++; }
    mic_drain(MIC_CH_L, &mic_acc[0]);
    mic_drain(MIC_CH_R, &mic_acc[1]);
    Cy_PDM_PCM_Channel_ClearInterrupt(CYBSP_PDM_HW, MIC_CH_L, CY_PDM_PCM_INTR_MASK);
    Cy_PDM_PCM_Channel_ClearInterrupt(CYBSP_PDM_HW, MIC_CH_R, CY_PDM_PCM_INTR_MASK);
}

static bool mic_init(void)
{
    if (Cy_PDM_PCM_Init(CYBSP_PDM_HW, &CYBSP_PDM_config) != CY_PDM_PCM_SUCCESS) { return false; }
    if (Cy_PDM_PCM_Channel_Init(CYBSP_PDM_HW, &channel_2_config, MIC_CH_L) != CY_PDM_PCM_SUCCESS) { return false; }
    if (Cy_PDM_PCM_Channel_Init(CYBSP_PDM_HW, &channel_3_config, MIC_CH_R) != CY_PDM_PCM_SUCCESS) { return false; }
    Cy_PDM_PCM_Channel_Enable(CYBSP_PDM_HW, MIC_CH_L);
    Cy_PDM_PCM_Channel_Enable(CYBSP_PDM_HW, MIC_CH_R);
    /* One interrupt (left channel trigger) drains both FIFOs; they run in lock-step. */
    Cy_PDM_PCM_Channel_ClearInterrupt(CYBSP_PDM_HW, MIC_CH_L, CY_PDM_PCM_INTR_MASK);
    Cy_PDM_PCM_Channel_SetInterruptMask(CYBSP_PDM_HW, MIC_CH_L, CY_PDM_PCM_INTR_RX_TRIGGER | CY_PDM_PCM_INTR_RX_OVERFLOW);
    const cy_stc_sysint_t irq = { .intrSrc = CYBSP_PDM_CHANNEL_2_IRQ, .intrPriority = 3U };
    if (Cy_SysInt_Init(&irq, mic_isr) != CY_SYSINT_SUCCESS) { return false; }
    NVIC_EnableIRQ(irq.intrSrc);
    Cy_PDM_PCM_Activate_Channel(CYBSP_PDM_HW, MIC_CH_L);
    Cy_PDM_PCM_Activate_Channel(CYBSP_PDM_HW, MIC_CH_R);
    return true;
}

/* Snapshot + reset one channel. dBFS: 0 = full-scale sine-ish, quiet room is typically -60..-50. */
static void mic_take(int i, float *dbfs, float *peak_dbfs, float *zc_hz, uint32_t *n)
{
    NVIC_DisableIRQ(CYBSP_PDM_CHANNEL_2_IRQ);
    mic_acc_t a = { mic_acc[i].sumsq, mic_acc[i].n, mic_acc[i].peak, mic_acc[i].zc, mic_acc[i].last };
    mic_acc[i].sumsq = 0; mic_acc[i].n = 0; mic_acc[i].peak = 0; mic_acc[i].zc = 0;
    NVIC_EnableIRQ(CYBSP_PDM_CHANNEL_2_IRQ);
    *n = a.n;
    if (a.n == 0) { *dbfs = *peak_dbfs = -120.0f; *zc_hz = 0; return; }
    float rms = sqrtf((float)a.sumsq / (float)a.n);
    *dbfs      = (rms    > 0.5f) ? 20.0f * log10f(rms / 32768.0f)          : -96.0f;
    *peak_dbfs = (a.peak > 0)    ? 20.0f * log10f((float)a.peak / 32768.0f) : -96.0f;
    *zc_hz     = (float)a.zc * (float)MIC_FS / (2.0f * (float)a.n);
}

static void mic_reset(void) { float d; uint32_t n; mic_take(0, &d, &d, &d, &n); mic_take(1, &d, &d, &d, &n); }

/* ------------------------------------------------------------------ BGT60TR13C 60 GHz radar (SPI SCB3)
 * Preset 'presence': 16 chirps x 128 samples, 10 frames/s. Per frame: Hann window + 128-pt FFT per chirp,
 * average over chirps (complex range profile), then frame-to-frame change per range bin = motion.
 * Motion at a bin -> something moved at that distance (people, hands, breathing at close range).        */
#define RADAR_NS        (RADAR_PRESENCE_BGT60TRXX_CONF_NUM_SAMPLES_PER_CHIRP)   /* 128 */
#define RADAR_NC        (RADAR_PRESENCE_BGT60TRXX_CONF_NUM_CHIRPS_PER_FRAME)    /* 16  */
#define RADAR_NBINS     (RADAR_NS / 2)
#define RADAR_FRAME     (RADAR_NS * RADAR_NC)
#define RADAR_BIN_M     (299792458.0f / (2.0f * (float)(RADAR_PRESENCE_BGT60TRXX_CONF_END_FREQ_HZ - RADAR_PRESENCE_BGT60TRXX_CONF_START_FREQ_HZ)))

static xensiv_bgt60trxx_mtb_t   radar;
static cy_stc_scb_spi_context_t radar_spi_ctx;
static bool     radar_ok = false;
static uint32_t radar_frames = 0, radar_errors = 0;
static uint16_t radar_buf[RADAR_FRAME];
static float    rp_re[RADAR_NBINS], rp_im[RADAR_NBINS];          /* complex range profile, current frame */
static float    rp_prev_re[RADAR_NBINS], rp_prev_im[RADAR_NBINS];
static float    rp_mag[RADAR_NBINS];                              /* static reflection strength */
static float    rp_motion[RADAR_NBINS];                           /* smoothed frame-to-frame change */
static float    radar_snr_thr = 6.0f;                             /* presence: peak motion / median motion */
static uint32_t radar_hold_ms = 2000, radar_last_seen = 0;
static uint32_t radar_last_frame_ms = 0;                         /* time of the last processed frame */
static uint32_t radar_session_frames = 0;                         /* frames since the last (re)configure */
/* Watchdog. Only unsigned elapsed-time compares (now - t), so millis() wraparound is harmless:
 * a recovery attempt runs when (now - radar_watch_ms) >= radar_backoff_ms. radar_watch_ms is refreshed by
 * every frame and every attempt; radar_backoff_ms is RADAR_STALL_MS while healthy and doubles per failure. */
static uint32_t radar_watch_ms = 0, radar_backoff_ms = 0;
static uint32_t radar_recoveries = 0;                             /* successful re-configurations after a stall */
#define RADAR_STALL_MS    (1000u)                                 /* 10 frame periods at 10 fps */
#define RADAR_BACKOFF_MAX (8000u)
static struct { float motion, range_m, snr; bool present; } radar_out;

static float fft_cos[RADAR_NS / 2], fft_sin[RADAR_NS / 2], hann[RADAR_NS];

static void radar_spi_isr(void) { Cy_SCB_SPI_Interrupt(CYBSP_SPI_CONTROLLER_HW, &radar_spi_ctx); }

static void fft_tables(void)
{
    for (int i = 0; i < RADAR_NS / 2; i++) {
        fft_cos[i] = cosf(2.0f * 3.14159265f * (float)i / (float)RADAR_NS);
        fft_sin[i] = -sinf(2.0f * 3.14159265f * (float)i / (float)RADAR_NS);
    }
    for (int i = 0; i < RADAR_NS; i++) { hann[i] = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * (float)i / (float)(RADAR_NS - 1)); }
}

/* In-place iterative radix-2 complex FFT, N = RADAR_NS. */
static void fft128(float *re, float *im)
{
    for (int i = 1, j = 0; i < RADAR_NS; i++) {
        int bit = RADAR_NS >> 1;
        for (; j & bit; bit >>= 1) { j ^= bit; }
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= RADAR_NS; len <<= 1) {
        int step = RADAR_NS / len;
        for (int i = 0; i < RADAR_NS; i += len) {
            for (int k = 0; k < len / 2; k++) {
                float wr = fft_cos[k * step], wi = fft_sin[k * step];
                int a = i + k, b = a + len / 2;
                float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr;        im[a] += xi;
            }
        }
    }
}

static int cmp_float(const void *a, const void *b) { float d = *(const float *)a - *(const float *)b; return (d > 0) - (d < 0); }

static void radar_process(void)
{
    static float re[RADAR_NS], im[RADAR_NS];
    memset(rp_re, 0, sizeof rp_re); memset(rp_im, 0, sizeof rp_im);
    for (int c = 0; c < RADAR_NC; c++) {
        const uint16_t *s = &radar_buf[c * RADAR_NS];
        float mean = 0;
        for (int n = 0; n < RADAR_NS; n++) { mean += (float)s[n]; }
        mean /= (float)RADAR_NS;
        for (int n = 0; n < RADAR_NS; n++) { re[n] = ((float)s[n] - mean) * hann[n]; im[n] = 0; }
        fft128(re, im);
        for (int k = 0; k < RADAR_NBINS; k++) { rp_re[k] += re[k] / RADAR_NC; rp_im[k] += im[k] / RADAR_NC; }
    }
    for (int k = 0; k < RADAR_NBINS; k++) {
        rp_mag[k] = sqrtf(rp_re[k] * rp_re[k] + rp_im[k] * rp_im[k]);
        float dr = rp_re[k] - rp_prev_re[k], di = rp_im[k] - rp_prev_im[k];
        float d = (radar_session_frames > 0) ? sqrtf(dr * dr + di * di) : 0.0f;
        rp_motion[k] = 0.6f * rp_motion[k] + 0.4f * d;
        rp_prev_re[k] = rp_re[k]; rp_prev_im[k] = rp_im[k];
    }
    /* Peak motion over bins 1..N-1 (bin 0 = DC / TX leakage), noise floor = median. */
    static float tmp[RADAR_NBINS];
    int kmax = 1;
    for (int k = 1; k < RADAR_NBINS; k++) { tmp[k - 1] = rp_motion[k]; if (rp_motion[k] > rp_motion[kmax]) { kmax = k; } }
    qsort(tmp, RADAR_NBINS - 1, sizeof(float), cmp_float);
    float floor_ = tmp[(RADAR_NBINS - 1) / 2] + 1e-3f;
    float off = 0;   /* parabolic interpolation of the peak position */
    if (kmax > 1 && kmax < RADAR_NBINS - 1) {
        float l = rp_motion[kmax - 1], c = rp_motion[kmax], r = rp_motion[kmax + 1], den = l - 2 * c + r;
        if (den < 0) { off = 0.5f * (l - r) / den; }
    }
    radar_out.motion  = rp_motion[kmax];
    radar_out.snr     = rp_motion[kmax] / floor_;
    radar_out.range_m = ((float)kmax + off) * RADAR_BIN_M;
    uint32_t now = millis();
    if (radar_out.snr > radar_snr_thr && radar_session_frames > 5) { radar_last_seen = now; }
    radar_out.present = radar_last_seen && (now - radar_last_seen) < radar_hold_ms;
    radar_frames++;
    radar_session_frames++;
    radar_last_frame_ms = now;
    radar_watch_ms = now;
    radar_backoff_ms = RADAR_STALL_MS;
}

/* Bounded replacement for xensiv_bgt60trxx_soft_reset(). The driver waits up to 0xFFFFFFFF register reads
 * (XENSIV_BGT60TRXX_RESET_WAIT_TIMEOUT) for the reset bit to clear, so a radar that stops answering
 * (held in reset, browned out) would freeze the whole board. Same steps, but at most ~2000 reads. */
static int32_t radar_soft_reset(xensiv_bgt60trxx_reset_t type)
{
    uint32_t v = 0;
    int32_t r = xensiv_bgt60trxx_get_reg(&radar.dev, XENSIV_BGT60TRXX_REG_MAIN, &v);
    if (r == XENSIV_BGT60TRXX_STATUS_OK) { r = xensiv_bgt60trxx_set_reg(&radar.dev, XENSIV_BGT60TRXX_REG_MAIN, v | (uint32_t)type); }
    for (uint32_t i = 0; (r == XENSIV_BGT60TRXX_STATUS_OK) && (i < 2000u); i++) {
        r = xensiv_bgt60trxx_get_reg(&radar.dev, XENSIV_BGT60TRXX_REG_MAIN, &v);
        if ((r == XENSIV_BGT60TRXX_STATUS_OK) && ((v & (uint32_t)type) == 0u)) {
            Cy_SysLib_Delay(10u);   /* same settle time as the driver (XENSIV_BGT60TRXX_SOFT_RESET_DELAY_MS) */
            return XENSIV_BGT60TRXX_STATUS_OK;
        }
    }
    return (r == XENSIV_BGT60TRXX_STATUS_OK) ? XENSIV_BGT60TRXX_STATUS_TIMEOUT_ERROR : r;
}

/* Stop chirps, empty the sensor FIFO, start frames. Never calls the driver's unbounded soft reset. */
static bool radar_restart(void)
{
    (void)radar_soft_reset(XENSIV_BGT60TRXX_RESET_FSM);
    if (radar_soft_reset(XENSIV_BGT60TRXX_RESET_FIFO) != XENSIV_BGT60TRXX_STATUS_OK) { return false; }
    Cy_GPIO_ClearInterrupt(CYBSP_RADAR_INT_PORT, CYBSP_RADAR_INT_PIN);
    return xensiv_bgt60trxx_start_frame(&radar.dev, true) == XENSIV_BGT60TRXX_STATUS_OK;
}

/* Hard-reset the radar, check that it answers (bounded), then load the preset and start frames.
 * Used by "radar on" and by the stall watchdog: after a radar reset/brown-out its registers are lost,
 * so restarting frames alone is not enough. Only calls the driver's config (which contains the unbounded
 * soft reset) once the chip has just completed a bounded soft reset, i.e. is known to be alive. */
static bool radar_configure(void)
{
    radar.dev.iface = &radar.iface;
    radar.dev.high_speed = false;
    xensiv_bgt60trxx_platform_spi_cs_set(&radar.iface, true);
    xensiv_bgt60trxx_platform_rst_set(&radar.iface, false);
    Cy_SysLib_Delay(1u);
    xensiv_bgt60trxx_platform_rst_set(&radar.iface, true);
    Cy_SysLib_Delay(1u);
    uint32_t id = 0;
    if (xensiv_bgt60trxx_get_reg(&radar.dev, XENSIV_BGT60TRXX_REG_CHIP_ID, &id) != XENSIV_BGT60TRXX_STATUS_OK) { return false; }
    if ((id == 0u) || ((id & 0x00FFFFFFu) == 0x00FFFFFFu)) { return false; }            /* nobody answering */
    if (radar_soft_reset(XENSIV_BGT60TRXX_RESET_SW) != XENSIV_BGT60TRXX_STATUS_OK) { return false; }
    if (xensiv_bgt60trxx_mtb_init(&radar, radar_presence_regs, RADAR_PRESENCE_BGT60TRXX_CONF_NUM_REGS) != CY_RSLT_SUCCESS) { return false; }
    /* IRQ pin goes high when one full frame is in the sensor FIFO; we poll the pin level (no NVIC handler). */
    if (xensiv_bgt60trxx_mtb_interrupt_init(&radar, RADAR_FRAME) != CY_RSLT_SUCCESS) { return false; }
    /* The library also unmasks the pin's GPIO interrupt. Nothing handles it (we only poll the level), so mask it. */
    Cy_GPIO_SetInterruptMask(CYBSP_RADAR_INT_PORT, CYBSP_RADAR_INT_PIN, 0u);
    Cy_GPIO_ClearInterrupt(CYBSP_RADAR_INT_PORT, CYBSP_RADAR_INT_PIN);
    if (!radar_restart()) { return false; }
    /* New session: forget the old profile, motion history and presence, so the first frames are never
     * compared against data from before an off/on or a recovery (that would look like motion). */
    memset(rp_prev_re, 0, sizeof rp_prev_re); memset(rp_prev_im, 0, sizeof rp_prev_im);
    memset(rp_motion, 0, sizeof rp_motion);
    memset(&radar_out, 0, sizeof radar_out);
    radar_last_seen = 0;
    radar_session_frames = 0;
    return true;
}

static bool radar_init(void)
{
    static bool spi_ready = false;
    if (!spi_ready) {
        if (Cy_SCB_SPI_Init(CYBSP_SPI_CONTROLLER_HW, &CYBSP_SPI_CONTROLLER_config, &radar_spi_ctx) != CY_SCB_SPI_SUCCESS) { return false; }
        const cy_stc_sysint_t irq = { .intrSrc = CYBSP_SPI_CONTROLLER_IRQ, .intrPriority = 2U };
        Cy_SysInt_Init(&irq, radar_spi_isr);
        NVIC_EnableIRQ(irq.intrSrc);
        Cy_SCB_SPI_SetActiveSlaveSelect(CYBSP_SPI_CONTROLLER_HW, CY_SCB_SPI_SLAVE_SELECT1);
        Cy_SCB_SPI_Enable(CYBSP_SPI_CONTROLLER_HW);

        radar.iface.scb_inst = CYBSP_SPI_CONTROLLER_HW;
        radar.iface.spi      = &radar_spi_ctx;
        radar.iface.sel_port = CYBSP_RSPI_CS_PORT;       radar.iface.sel_pin = CYBSP_RSPI_CS_PIN;
        radar.iface.rst_port = CYBSP_RADAR_RESET_PORT;   radar.iface.rst_pin = CYBSP_RADAR_RESET_PIN;
        radar.iface.irq_port = CYBSP_RADAR_INT_PORT;     radar.iface.irq_pin = CYBSP_RADAR_INT_PIN;
        radar.iface.irq_num  = CYBSP_RADAR_INT_IRQ;
        Cy_GPIO_SetSlewRate(CYBSP_RSPI_MOSI_PORT, CYBSP_RSPI_MOSI_PIN, CY_GPIO_SLEW_FAST);
        Cy_GPIO_SetDriveSel(CYBSP_RSPI_MOSI_PORT, CYBSP_RSPI_MOSI_PIN, CY_GPIO_DRIVE_1_8);
        Cy_GPIO_SetSlewRate(CYBSP_RSPI_CLK_PORT, CYBSP_RSPI_CLK_PIN, CY_GPIO_SLEW_FAST);
        Cy_GPIO_SetDriveSel(CYBSP_RSPI_CLK_PORT, CYBSP_RSPI_CLK_PIN, CY_GPIO_DRIVE_1_8);
        fft_tables();
        spi_ready = true;
    }
    if (!radar_configure()) { return false; }
    radar_watch_ms = millis();        /* the watchdog counts from now; not live until the first frame */
    radar_backoff_ms = RADAR_STALL_MS;
    return true;
}

/* Polled, flow-controlled FIFO burst read. Replaces xensiv_bgt60trxx_get_fifo_data() (Linear R44-90):
 * the driver's interrupt-driven transfer can lose RX words to an RX FIFO overflow when the SPI ISR is
 * late (the overflow interrupt is masked, so PDL never notices), and then it busy-waits forever for
 * words that will never arrive. That froze the board with the UART silent; it was NOT a reset.
 * Here at most RADAR_INFLIGHT words are clocked out but unread, so the RX FIFO cannot overflow, and a
 * no-progress timeout turns any stuck transfer into an error instead of a hang. */
#ifndef XENSIV_BGT60TRXX_REG_FIFO_TR13C
#define XENSIV_BGT60TRXX_REG_FIFO_TR13C (0x60U)
#endif
#define RADAR_INFLIGHT  (32u)
static uint32_t radar_timeouts = 0, radar_overflows = 0, radar_stalls = 0;

static int32_t radar_fifo_read(uint16_t *dst, uint32_t n)
{
    CySCB_Type *b = CYBSP_SPI_CONTROLLER_HW;
    uint32_t gsr0 = 0;
    uint32_t cmd  = xensiv_bgt60trxx_platform_word_reverse(0xFF000000UL | (XENSIV_BGT60TRXX_REG_FIFO_TR13C << 17));

    xensiv_bgt60trxx_platform_spi_cs_set(&radar.iface, false);
    int32_t r = xensiv_bgt60trxx_platform_spi_transfer(&radar.iface, (uint8_t *)&cmd, (uint8_t *)&gsr0, 4u);
    if ((r == XENSIV_BGT60TRXX_STATUS_OK) &&
        (gsr0 & (XENSIV_BGT60TRXX_REG_GSR0_FOU_ERR_MSK | XENSIV_BGT60TRXX_REG_GSR0_SPI_BURST_ERR_MSK |
                 XENSIV_BGT60TRXX_REG_GSR0_CLK_NUM_ERR_MSK)) != 0u) {
        r = XENSIV_BGT60TRXX_STATUS_GSR0_ERROR;
    }
    if (r == XENSIV_BGT60TRXX_STATUS_OK) {
        CY_REG32_CLR_SET(SCB_TX_CTRL(b), SCB_TX_CTRL_DATA_WIDTH, 11u);     /* 12-bit samples */
        CY_REG32_CLR_SET(SCB_RX_CTRL(b), SCB_RX_CTRL_DATA_WIDTH, 11u);
        Cy_SCB_SetByteMode(b, false);
        Cy_SCB_SPI_ClearRxFifoStatus(b, CY_SCB_SPI_RX_OVERFLOW);
        uint32_t sent = 0, got = 0, idle = 0;
        while (got < n) {
            bool progress = false;
            while ((sent < n) && ((sent - got) < RADAR_INFLIGHT) && (Cy_SCB_SPI_Write(b, 0u) != 0u)) { sent++; progress = true; }
            for (uint32_t k = Cy_SCB_SPI_GetNumInRxFifo(b); (k > 0u) && (got < n); k--) {
                dst[got++] = (uint16_t)Cy_SCB_SPI_Read(b);
                progress = true;
            }
            if (progress) { idle = 0; }
            else if (++idle > 200000u) { radar_timeouts++; r = XENSIV_BGT60TRXX_STATUS_COM_ERROR; break; }
        }
        if (Cy_SCB_SPI_GetRxFifoStatus(b) & CY_SCB_SPI_RX_OVERFLOW) { radar_overflows++; r = XENSIV_BGT60TRXX_STATUS_COM_ERROR; }
        if (r != XENSIV_BGT60TRXX_STATUS_OK) {
            while (!Cy_SCB_SPI_IsTxComplete(b) && (++idle < 400000u)) { }
            Cy_SCB_SPI_ClearTxFifo(b);
            Cy_SCB_SPI_ClearRxFifo(b);
        }
        Cy_SCB_SPI_ClearRxFifoStatus(b, CY_SCB_SPI_RX_OVERFLOW);
    }
    xensiv_bgt60trxx_platform_spi_cs_set(&radar.iface, true);
    return r;
}

/* True while frames keep arriving. A stale result must never be reported as live presence. */
static bool radar_live(void)
{
    return radar_ok && (radar_session_frames > 0) && ((millis() - radar_last_frame_ms) < RADAR_STALL_MS);
}

static void radar_poll(void)
{
    if (!radar_ok) { return; }
    if (!Cy_GPIO_Read(CYBSP_RADAR_INT_PORT, CYBSP_RADAR_INT_PIN)) {
        /* Watchdog: no frame for RADAR_STALL_MS -> drop presence, fully re-configure the radar.
         * While it keeps failing, retry with back-off (1, 2, 4, 8 s) so the shell stays responsive. */
        uint32_t now = millis();
        if ((now - radar_watch_ms) >= radar_backoff_ms) {
            radar_stalls++;
            radar_out.present = false;
            radar_session_frames = 0;          /* not live again until a new frame arrives */
            if (radar_configure()) { radar_recoveries++; }
            radar_watch_ms = millis();
            radar_backoff_ms = (radar_backoff_ms * 2u > RADAR_BACKOFF_MAX) ? RADAR_BACKOFF_MAX : radar_backoff_ms * 2u;
        }
        return;
    }
    Cy_GPIO_ClearInterrupt(CYBSP_RADAR_INT_PORT, CYBSP_RADAR_INT_PIN);
    if (radar_fifo_read(radar_buf, RADAR_FRAME) == XENSIV_BGT60TRXX_STATUS_OK) {
        radar_process();
    } else {
        radar_errors++;
        if (!radar_restart()) { radar_out.present = false; }   /* the watchdog keeps retrying */
    }
}

/* ------------------------------------------------------------------ JSON output */
enum { S_IMU = 1, S_SHT = 2, S_DPS = 4, S_IO = 8, S_MIC = 16, S_RADAR = 32, S_MAG = 64,
       S_ALL = S_IMU | S_SHT | S_DPS | S_IO | S_MIC | S_RADAR | S_MAG };   /* 127 */

/* Magnetometer keys. acc = BMI270 accel (m/s^2) for tilt compensation, or NULL if unavailable. */
static void emit_mag(const float *acc)
{
    float m[3], t, h = 0.0f;
    bool tilt = false;
    if (!mag_read(m, &t)) {
        printf(",\"mag\":null,\"mag_temp\":null,\"heading\":null,\"tilt_ok\":false");
        return;
    }
    printf(",\"mag\":[%.2f,%.2f,%.2f],\"mag_temp\":%.2f", (double)m[0], (double)m[1], (double)m[2], (double)t);
    if (mag_heading(m, acc, &h, &tilt)) { printf(",\"heading\":%.1f", (double)h); }
    else { printf(",\"heading\":null"); }
    printf(",\"tilt_ok\":%s,\"mag_cal\":%s", tilt ? "true" : "false", mag_status()->cal_valid ? "true" : "false");
}

/* oneshot: "read" (fresh SHT40 measurement, may wait ~10 ms); otherwise a stream sample (cached SHT40). */
static void emit_sensors(int what, bool oneshot)
{
    printf("{\"t\":%lu", (unsigned long)millis());
    /* One BMI270 read shared by the IMU keys and the magnetometer tilt compensation. */
    float a[3], g[3];
    bool acc_ok = (what & (S_IMU | S_MAG)) ? bmi270_read(a, g) : false;
    if (what & S_IMU) {
        if (acc_ok) {
            printf(",\"acc\":[%.3f,%.3f,%.3f],\"gyr\":[%.2f,%.2f,%.2f]",
                   (double)a[0], (double)a[1], (double)a[2], (double)g[0], (double)g[1], (double)g[2]);
        } else { printf(",\"acc\":null,\"gyr\":null"); }
    }
    if (what & S_SHT) {
        if (oneshot ? sht40_fresh() : sht40_stream()) {
            printf(",\"temp\":%.2f,\"rh\":%.2f,\"rh_age_ms\":%lu", (double)sht.t, (double)sht.rh,
                   (unsigned long)(millis() - sht.t_ms));
        } else { printf(",\"temp\":null,\"rh\":null"); }
    }
    if (what & S_DPS) {
        float pa, t;
        if (dps368_read(&pa, &t)) {
            float alt = 44330.0f * (1.0f - powf(pa / 101325.0f, 0.1903f));
            printf(",\"press_hpa\":%.3f,\"press_temp\":%.2f,\"alt_m\":%.2f", (double)(pa / 100.0f), (double)t, (double)alt);
        } else { printf(",\"press_hpa\":null"); }
    }
    if (what & S_IO) {
        printf(",\"btn\":%d,\"led\":[%d,%d],\"rgb\":[%d,%d,%d]", btn_pressed(), led_state[0], led_state[1],
               rgb_state[0], rgb_state[1], rgb_state[2]);
    }
    if ((what & S_MIC) && mic_ok) {
        /* Statistics cover the time since the previous mic sample (stream period, or 100 ms for a one-shot read). */
        float d0, p0, z0, d1, p1, z1; uint32_t n0, n1;
        mic_take(0, &d0, &p0, &z0, &n0);
        mic_take(1, &d1, &p1, &z1, &n1);
        printf(",\"mic_db\":[%.1f,%.1f],\"mic_peak_db\":[%.1f,%.1f],\"mic_zc_hz\":%.0f,\"mic_n\":%lu",
               (double)d0, (double)d1, (double)p0, (double)p1, (double)z0, (unsigned long)n0);
    }
    if ((what & S_RADAR) && radar_ok) {
        if (radar_live()) {
            printf(",\"presence\":%s,\"radar_live\":true,\"range_m\":%.2f,\"motion\":%.1f,\"snr\":%.1f,\"frames\":%lu",
                   radar_out.present ? "true" : "false", (double)radar_out.range_m, (double)radar_out.motion,
                   (double)radar_out.snr, (unsigned long)radar_frames);
        } else {   /* no fresh frame: never report old numbers as current */
            printf(",\"presence\":false,\"radar_live\":false,\"range_m\":null,\"motion\":null,\"snr\":null,\"frames\":%lu",
                   (unsigned long)radar_frames);
        }
    }
    if (what & S_MAG) { emit_mag(acc_ok ? a : NULL); }
    printf("}\r\n");
}

static int parse_what(const char *s)
{
    if (!s || !*s || !strcmp(s, "all")) { return S_ALL; }
    if (!strcmp(s, "imu")) { return S_IMU; }
    if (!strcmp(s, "env")) { return S_SHT | S_DPS; }
    if (!strcmp(s, "sht")) { return S_SHT; }
    if (!strcmp(s, "dps")) { return S_DPS; }
    if (!strcmp(s, "io"))  { return S_IO; }
    if (!strcmp(s, "mic")) { return S_MIC; }
    if (!strcmp(s, "radar")) { return S_RADAR; }
    if (!strcmp(s, "mag"))   { return S_MAG; }
    if (!strcmp(s, "compass")) { return S_IMU | S_MAG; }
    return 0;   /* unknown target: the caller reports an error instead of silently sending everything */
}

/* ------------------------------------------------------------------ commands */
static uint32_t stream_period = 0, stream_next = 0;
static int stream_what = S_ALL;
static bool echo = true;

static void ok(const char *cmd)  { printf("{\"ok\":true,\"cmd\":\"%s\"}\r\n", cmd); }
static void err(const char *msg) { printf("{\"ok\":false,\"err\":\"%s\"}\r\n", msg); }

/* Command line being typed. File-static so a baud switch can drop a half-received line. */
static char   rx_line[128];
static size_t rx_len = 0;
static bool   rx_bad = false;   /* the line being received saw a framing error / overflow: drop it at its end */
static uint32_t rx_frame_errors = 0, rx_overflows = 0;   /* debug UART RX error counters */

/* Link speed (see "baud"). Boot is always 115200 (BSP config). */
#define BAUD_DEFAULT        (115200u)
#define BAUD_CONFIRM_MS     (2000u)
#define BAUD_GARBAGE_MAX    (3u)       /* this many non-"baud ok" lines while pending -> revert early */
static bool     baud_pending = false;
static uint32_t baud_t0 = 0, baud_garbage = 0;
static uint32_t baud_switches = 0, baud_reverts = 0;
/* Link watchdog: at a fast rate, BAUD_FE_MAX framing errors within BAUD_FE_WINDOW_MS mean the host is talking at
 * another speed (e.g. it lost the handshake, or a fresh program probes at 115200). Fall back to 115200 so the
 * board can never strand itself at a rate nobody uses. e84.py probes with a burst of NUL bytes to trigger this. */
#define BAUD_FE_MAX         (4u)
#define BAUD_FE_WINDOW_MS   (1000u)
static uint32_t baud_fe_seen = 0, baud_fe_t0 = 0, baud_fe_n = 0, baud_fe_reverts = 0;
/* Fresh window at every rate change, so glitches from one switch never count against the next. */
static void baud_fe_reset(void) { baud_fe_n = 0; baud_fe_t0 = millis(); baud_fe_seen = rx_frame_errors; }

static void cmd_info(void)
{
    sht40_settle();   /* a busy SHT40 NACKs the probe; finish its measurement first */
    printf("{\"fw\":\"%s\",\"ver\":\"%s\",\"board\":\"KIT_PSE84_AI\",\"core\":\"CM33_NS\",\"uptime_ms\":%lu,"
           "\"reset_reason\":\"0x%08lx\",\"i2c\":%s,\"sensors\":{\"bmi270\":%s,\"sht40\":%s,\"dps368\":%s,\"mic\":%s,\"radar\":%s,\"bmm350\":%s},\"mic_overflows\":%lu",
           FW_NAME, FW_VERSION, (unsigned long)millis(), (unsigned long)Cy_SysLib_GetResetReason(), i2c_ok ? "true" : "false",
           bmi_ok ? "true" : "false", i2c_probe(ADDR_SHT40) ? "true" : "false", dps.ok ? "true" : "false",
           mic_ok ? "true" : "false", radar_ok ? "true" : "false", mag_status()->ok ? "true" : "false",
           (unsigned long)mic_overflows);
    printf(",\"baud\":%lu,\"rx_frame_err\":%lu,\"rx_overflow\":%lu}\r\n",
           (unsigned long)debug_uart_baud(), (unsigned long)rx_frame_errors, (unsigned long)rx_overflows);
}

/* Report the live acquisition state independently of the current stream group. */
static void cmd_workbench(void)
{
    printf("{\"cmd\":\"workbench\",\"protocol\":1,\"stream_period_ms\":%lu,"
           "\"stream_mask\":%d,\"radar_enabled\":%s,\"radar_live\":%s,"
           "\"radar_frames\":%lu,\"mag_calibrated\":%s,\"mic_channels\":%u}\r\n",
           (unsigned long)stream_period, stream_what,
           radar_ok ? "true" : "false", radar_live() ? "true" : "false",
           (unsigned long)radar_frames, mag_status()->cal_valid ? "true" : "false",
           mic_ok ? 2u : 0u);
}

/* ------------------------------------------------------------------ link speed
 * "baud <rate>": ack at the OLD rate, stop any stream (not resumed), drain TX, switch SCB2, clear the RX FIFO,
 * its error flags and the line buffer, then wait up to 2 s for "baud ok" at the NEW rate. Confirmed: ack at
 * the new rate. Timeout or BAUD_GARBAGE_MAX other lines: back to 115200 and print {"baud":115200,"reverted":true}. */
static void baud_switch(uint32_t rate)
{
    (void)debug_uart_apply(rate, NULL);   /* on a clock/oversample error it falls back to 115200 itself */
    rx_len = 0;
    rx_bad = false;
    baud_fe_reset();
}

/* Count and clear RX framing error / FIFO overflow. Returns true if either was set. */
static bool rx_check_errors(void)
{
    uint32_t st = Cy_SCB_UART_GetRxFifoStatus(CYBSP_DEBUG_UART_HW) & (CY_SCB_UART_RX_ERR_FRAME | CY_SCB_UART_RX_OVERFLOW);
    if (!st) { return false; }
    if (st & CY_SCB_UART_RX_ERR_FRAME) { rx_frame_errors++; }
    if (st & CY_SCB_UART_RX_OVERFLOW)  { rx_overflows++; }
    Cy_SCB_UART_ClearRxFifoStatus(CYBSP_DEBUG_UART_HW, st);
    return true;
}

static void baud_revert(void)
{
    baud_pending = false;
    baud_reverts++;
    baud_switch(BAUD_DEFAULT);
    printf("{\"baud\":%lu,\"reverted\":true}\r\n", (unsigned long)BAUD_DEFAULT);
}

/* Called for every complete line while a switch waits for its confirmation. */
static void baud_pending_line(const char *s)
{
    while (*s == ' ' || *s == '\t') { s++; }
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) { n--; }
    if (n == 7 && !strncmp(s, "baud ok", 7)) {
        baud_pending = false;
        printf("{\"ok\":true,\"cmd\":\"baud ok\",\"rate\":%lu}\r\n", (unsigned long)debug_uart_baud());
        return;
    }
    /* glitch bytes from the host's line-coding change: ignore quietly, but not forever */
    if (++baud_garbage >= BAUD_GARBAGE_MAX) { baud_revert(); }
}

static void cmd_baud(int argc, char **argv)
{
    if (argc == 1) {
        uint32_t ovs = 0, div = 0;
        debug_uart_settings(&ovs, &div);
        printf("{\"baud\":%lu,\"actual\":%lu,\"ovs\":%lu,\"div\":%lu,\"pending\":%s,\"rates\":[115200,1000000,2000000],"
               "\"switches\":%lu,\"reverts\":%lu,\"fe_reverts\":%lu,\"rx_frame_err\":%lu,\"rx_overflow\":%lu}\r\n",
               (unsigned long)debug_uart_baud(), (unsigned long)debug_uart_actual(debug_uart_baud()),
               (unsigned long)ovs, (unsigned long)div, baud_pending ? "true" : "false",
               (unsigned long)baud_switches, (unsigned long)baud_reverts, (unsigned long)baud_fe_reverts,
               (unsigned long)rx_frame_errors, (unsigned long)rx_overflows);
        return;
    }
    if (argc == 2 && !strcmp(argv[1], "ok")) {   /* not pending (see baud_pending_line): idempotent */
        printf("{\"ok\":true,\"cmd\":\"baud ok\",\"rate\":%lu}\r\n", (unsigned long)debug_uart_baud());
        return;
    }
    char *e = NULL;
    unsigned long r = (argc == 2) ? strtoul(argv[1], &e, 10) : 0ul;
    if (argc != 2 || e == argv[1] || *e || !debug_uart_rate_supported((uint32_t)r)) {
        err("baud: unsupported rate (115200|1000000|2000000)");
        return;
    }
    stream_period = 0;   /* stop streaming; the host restarts it after the switch */
    printf("{\"ok\":true,\"cmd\":\"baud\",\"rate\":%lu,\"actual\":%lu,\"confirm_ms\":%lu}\r\n",
           r, (unsigned long)debug_uart_actual((uint32_t)r), (unsigned long)BAUD_CONFIRM_MS);
    baud_switch((uint32_t)r);   /* drains TX first, so the ack above leaves at the old rate */
    baud_switches++;
    baud_pending = true;
    baud_garbage = 0;
    baud_t0 = millis();
}

/* mag                -> status: ok, addresses, odr/avg, calibration, error counters
 * mag init           -> full I3C + BMM350 re-init (can block up to ~5 s per PDL CCC on a faulty bus)
 * mag cal start      -> collect min/max (rotate the board through all orientations; auto-stop after 60 s)
 * mag cal stop       -> compute hard-iron offsets + per-axis soft-iron scales (after a 60 s auto-stop:
 *                       reports that saved result once, with "auto":true)
 * mag cal clear      -> back to no calibration                                                          */
static void cmd_mag(int argc, char **argv)
{
    const mag_status_t *m = mag_status();
    if (argc == 2 && !strcmp(argv[1], "init")) {
        if (mag_init()) { ok("mag init"); } else { err("mag init failed"); }
    } else if (argc == 3 && !strcmp(argv[1], "cal") && !strcmp(argv[2], "start")) {
        if (mag_cal_start(millis())) { ok("mag cal start"); } else { err("mag not ok (try: mag init)"); }
    } else if (argc == 3 && !strcmp(argv[1], "cal") && !strcmp(argv[2], "stop")) {
        float sp[3];
        bool good, autos = false;
        if (m->cal_active) {
            good = mag_cal_stop(sp);
        } else if (m->cal_auto_stopped) {
            /* the 60 s auto-stop already computed the result: report it once */
            good = m->cal_last_ok;
            sp[0] = m->cal_last_span[0]; sp[1] = m->cal_last_span[1]; sp[2] = m->cal_last_span[2];
            autos = true;
            mag_cal_ack_auto_stop();
        } else {
            err("mag cal not running");
            return;
        }
        if (!good) {
            printf("{\"ok\":false,\"err\":\"mag cal: insufficient coverage\",\"n\":%lu,\"span\":[%.1f,%.1f,%.1f]%s}\r\n",
                   (unsigned long)m->cal_n, (double)sp[0], (double)sp[1], (double)sp[2], autos ? ",\"auto\":true" : "");
            return;
        }
        printf("{\"ok\":true,\"cmd\":\"mag cal stop\",\"n\":%lu,\"span\":[%.1f,%.1f,%.1f],\"off\":[%.2f,%.2f,%.2f],\"scl\":[%.3f,%.3f,%.3f]%s}\r\n",
               (unsigned long)m->cal_n, (double)sp[0], (double)sp[1], (double)sp[2],
               (double)m->cal_off[0], (double)m->cal_off[1], (double)m->cal_off[2],
               (double)m->cal_scl[0], (double)m->cal_scl[1], (double)m->cal_scl[2], autos ? ",\"auto\":true" : "");
    } else if (argc == 3 && !strcmp(argv[1], "cal") && !strcmp(argv[2], "clear")) {
        mag_cal_clear();
        ok("mag cal clear");
    } else if (argc == 1) {
        printf("{\"mag\":{\"ok\":%s,\"sensor\":\"BMM350\",\"chip_id\":\"0x%02x\",\"static\":\"0x%02x\",\"dyn\":\"0x%02x\","
               "\"odr_hz\":%u,\"avg\":%u,\"cal\":{\"active\":%s,\"valid\":%s,\"n\":%lu,"
               "\"off\":[%.2f,%.2f,%.2f],\"scl\":[%.3f,%.3f,%.3f]},\"reads\":%lu,\"inits\":%lu,"
               "\"errors\":{\"read\":%lu,\"consecutive\":%lu,\"i3c\":%lu,\"i3c_timeouts\":%lu,\"init_fails\":%lu,\"last_init\":%ld}}}\r\n",
               m->ok ? "true" : "false", m->chip_id, (unsigned)MAG_STATIC_ADDR, m->dyn_addr,
               (unsigned)MAG_ODR_HZ, (unsigned)MAG_AVG, m->cal_active ? "true" : "false", m->cal_valid ? "true" : "false",
               (unsigned long)m->cal_n, (double)m->cal_off[0], (double)m->cal_off[1], (double)m->cal_off[2],
               (double)m->cal_scl[0], (double)m->cal_scl[1], (double)m->cal_scl[2],
               (unsigned long)m->reads, (unsigned long)m->inits, (unsigned long)m->read_errors,
               (unsigned long)m->consecutive_errors, (unsigned long)m->i3c_errors, (unsigned long)m->i3c_timeouts,
               (unsigned long)m->init_fails, (long)m->last_init_err);
    } else {
        err("usage: mag [init|cal start|cal stop|cal clear]");
    }
}

/* Radio work runs in its own task; only the shell task writes to UART. */
static TaskHandle_t wifi_task;
static QueueHandle_t wifi_results;
static volatile bool wifi_busy;
static volatile cy_rslt_t wifi_result;
static volatile unsigned wifi_dropped;

static void wifi_found(cy_wcm_scan_result_t *entry, void *context, cy_wcm_scan_status_t status)
{
    (void)context;
    if (status == CY_WCM_SCAN_COMPLETE) {
        wifi_busy = false;
    } else if (entry && xQueueSend(wifi_results, entry, 0) != pdPASS) {
        wifi_dropped++;
    }
}

static mtb_hal_sdio_t wifi_sdio;
static cy_stc_sd_host_context_t wifi_host_context;
static cy_wcm_config_t wifi_config;

static void wifi_sdio_irq(void)
{
    mtb_hal_sdio_process_interrupt(&wifi_sdio);
}

static void wifi_host_wake_irq(void)
{
    mtb_hal_gpio_process_interrupt(&wifi_config.wifi_host_wake_pin);
}

/* Follow the KIT_PSE84_AI Wi-Fi example's HAL setup before starting WCM. */
static cy_rslt_t wifi_setup(void)
{
    const cy_stc_sysint_t sdio_irq = { .intrSrc = CYBSP_WIFI_SDIO_IRQ, .intrPriority = 7U };
    const cy_stc_sysint_t wake_irq = { .intrSrc = CYBSP_WIFI_HOST_WAKE_IRQ, .intrPriority = 2U };
    const mtb_hal_sdio_cfg_t bus = { .frequencyhal_hz = 25000000U, .block_size = 64U };

    cy_rslt_t result = mtb_hal_sdio_setup(&wifi_sdio, &CYBSP_WIFI_SDIO_sdio_hal_config,
                                         NULL, &wifi_host_context);
    if (result != CY_RSLT_SUCCESS) return result;
    Cy_SD_Host_Enable(CYBSP_WIFI_SDIO_HW);
    result = Cy_SD_Host_Init(CYBSP_WIFI_SDIO_HW, CYBSP_WIFI_SDIO_sdio_hal_config.host_config,
                            &wifi_host_context);
    if (result != CY_RSLT_SUCCESS) return result;
    Cy_SD_Host_SetHostBusWidth(CYBSP_WIFI_SDIO_HW, CY_SD_HOST_BUS_WIDTH_4_BIT);
    result = mtb_hal_sdio_configure(&wifi_sdio, &bus);
    if (result != CY_RSLT_SUCCESS) return result;

    mtb_hal_gpio_setup(&wifi_config.wifi_wl_pin, CYBSP_WIFI_WL_REG_ON_PORT_NUM, CYBSP_WIFI_WL_REG_ON_PIN);
    mtb_hal_gpio_setup(&wifi_config.wifi_host_wake_pin, CYBSP_WIFI_HOST_WAKE_PORT_NUM, CYBSP_WIFI_HOST_WAKE_PIN);
    result = Cy_SysInt_Init(&sdio_irq, wifi_sdio_irq);
    if (result != CY_RSLT_SUCCESS) return result;
    result = Cy_SysInt_Init(&wake_irq, wifi_host_wake_irq);
    if (result != CY_RSLT_SUCCESS) return result;
    NVIC_EnableIRQ(CYBSP_WIFI_SDIO_IRQ);
    NVIC_EnableIRQ(CYBSP_WIFI_HOST_WAKE_IRQ);
    wifi_config.interface = CY_WCM_INTERFACE_TYPE_STA;
    wifi_config.wifi_interface_instance = &wifi_sdio;
    return cy_wcm_init(&wifi_config);
}

static void wifi_worker(void *arg)
{
    (void)arg;
    bool initialized = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!initialized) {
            wifi_result = wifi_setup();
            initialized = wifi_result == CY_RSLT_SUCCESS;
        }
        if (initialized) {
            wifi_result = cy_wcm_start_scan(wifi_found, NULL, NULL);
        }
        if (wifi_result != CY_RSLT_SUCCESS) {
            wifi_busy = false;
        }
    }
}

int workbench_ble_start(void);
bool workbench_ble_ready(void);
unsigned workbench_ble_alert_level(void);

static void cmd_ble(bool enable)
{
    static bool started;
    int result = 0;
    if (enable && !started) {
        result = workbench_ble_start();
        started = result == 0;
    }
    printf("{\"cmd\":\"ble\",\"started\":%s,\"ready\":%s,\"alert\":%u,\"result\":%d}\r\n",
           started ? "true" : "false", workbench_ble_ready() ? "true" : "false",
           workbench_ble_alert_level(), result);
}

static void cmd_wifi(const char *action)
{
    if (!wifi_task) {
        err("Wi-Fi worker unavailable");
        return;
    }
    if (action && !strcmp(action, "scan")) {
        if (wifi_busy) {
            err("Wi-Fi scan already running");
            return;
        }
        xQueueReset(wifi_results);
        wifi_dropped = 0;
        wifi_result = CY_RSLT_SUCCESS;
        wifi_busy = true;
        xTaskNotifyGive(wifi_task);
        ok("wifi scan");
        return;
    }
    if (action && !strcmp(action, "next")) {
        cy_wcm_scan_result_t entry;
        if (xQueueReceive(wifi_results, &entry, 0) == pdPASS) {
            /* Byte encoding preserves arbitrary SSIDs and keeps the reply valid JSON. */
            printf("{\"cmd\":\"wifi next\",\"ssid_hex\":\"");
            for (size_t i = 0; i < sizeof(entry.SSID) - 1 && entry.SSID[i]; ++i) {
                printf("%02x", (unsigned)entry.SSID[i]);
            }
            printf("\",\"bssid\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"rssi\":%d,\"channel\":%u}\r\n",
                   (unsigned)entry.BSSID[0], (unsigned)entry.BSSID[1], (unsigned)entry.BSSID[2],
                   (unsigned)entry.BSSID[3], (unsigned)entry.BSSID[4], (unsigned)entry.BSSID[5],
                   (int)entry.signal_strength, (unsigned)entry.channel);
            return;
        }
    } else if (action) {
        err("use wifi, wifi scan or wifi next");
        return;
    }
    printf("{\"cmd\":\"wifi\",\"busy\":%s,\"queued\":%u,\"dropped\":%u,\"result\":%lu}\r\n",
           wifi_busy ? "true" : "false", (unsigned)uxQueueMessagesWaiting(wifi_results),
           wifi_dropped, (unsigned long)wifi_result);
}

static void handle(char *line)
{
    char *argv[12];
    int argc = 0;
    for (char *tok = strtok(line, " \t"); tok && argc < 12; tok = strtok(NULL, " \t")) { argv[argc++] = tok; }
    if (argc == 0) { return; }
    const char *c = argv[0];

    if (!strcmp(c, "help")) {
        printf("{\"help\":\"info | workbench | wifi [scan|next] | ping | baud [115200|1000000|2000000|ok] | led <1|2> <0|1|t> | rgb <r> <g> <b> | btn | read [all|imu|env|sht|dps|io|mic|radar|mag|compass] | "
               "stream <hz>|off [what] | radar [on|off|profile|thr <snr>|hold <ms>] | mag [init|cal start|cal stop|cal clear] | i2cscan | i2cr <addr> <reg> <n> | i2cw <addr> <reg> <bytes..> | echo <0|1> | reset\"}\r\n");
    } else if (!strcmp(c, "ping")) {
        printf("{\"pong\":%lu}\r\n", (unsigned long)millis());
    } else if (!strcmp(c, "info")) {
        cmd_info();
    } else if (!strcmp(c, "ble") && (argc == 1 || (argc == 2 && !strcmp(argv[1], "on")))) {
        cmd_ble(argc == 2);
    } else if (!strcmp(c, "wifi")) {
        cmd_wifi(argc == 2 ? argv[1] : NULL);
    } else if (!strcmp(c, "workbench")) {
        cmd_workbench();
    } else if (!strcmp(c, "baud")) {
        cmd_baud(argc, argv);
    } else if (!strcmp(c, "led") && argc == 3) {
        int n = atoi(argv[1]);
        if (n < 1 || n > 2) { err("led must be 1 or 2"); return; }
        led_set(n, (argv[2][0] == 't') ? 2 : (atoi(argv[2]) != 0));
        ok("led");
    } else if (!strcmp(c, "rgb") && argc == 4) {
        rgb_set(atoi(argv[1]) != 0, atoi(argv[2]) != 0, atoi(argv[3]) != 0);
        ok("rgb");
    } else if (!strcmp(c, "btn")) {
        printf("{\"btn\":%d}\r\n", btn_pressed());
    } else if (!strcmp(c, "read")) {
        int w = parse_what(argc > 1 ? argv[1] : NULL);
        if (!w) { err("unknown read target (try help)"); return; }
        if ((w & S_MIC) && mic_ok && !stream_period) { mic_reset(); Cy_SysLib_Delay(100); }
        emit_sensors(w, true);
    } else if (!strcmp(c, "stream") && argc >= 2) {
        int hz = atoi(argv[1]);
        if (!strcmp(argv[1], "off") || hz <= 0) { stream_period = 0; ok("stream"); return; }
        if (hz > 100) { hz = 100; }
        int w = parse_what(argc > 2 ? argv[2] : NULL);
        if (!w) { err("unknown stream target (try help)"); return; }
        if (w & S_SHT) { (void)sht40_fresh(); }   /* prime the SHT40 cache so the first sample has T/RH */
        stream_period = 1000u / (uint32_t)hz;
        stream_what = w;
        stream_next = millis();
        ok("stream");
    } else if (!strcmp(c, "radar")) {
        /* radar            -> status + config
         * radar profile    -> 64 range bins: static reflection and motion
         * radar thr <snr>  -> presence threshold (default 6)
         * radar hold <ms>  -> how long presence stays true after the last motion */
        if (argc == 2 && !strcmp(argv[1], "on")) { if (!radar_ok) { radar_ok = radar_init(); } if (radar_ok) { ok("radar on"); } else { err("radar init failed"); } return; }
        if (argc == 2 && !strcmp(argv[1], "off")) {
            if (radar_ok) { (void)radar_soft_reset(XENSIV_BGT60TRXX_RESET_FSM); }
            radar_ok = false;
            radar_out.present = false;
            if (radar.iface.rst_port != NULL) { xensiv_bgt60trxx_platform_rst_set(&radar.iface, false); }   /* hold in reset (boot already does) */
            ok("radar off");
            return;
        }
        if (!radar_ok) { err("radar off (turn it on with: radar on)"); return; }
        if (argc >= 2 && !strcmp(argv[1], "profile")) {
            printf("{\"bin_m\":%.4f,\"static\":[", (double)RADAR_BIN_M);
            for (int k = 0; k < RADAR_NBINS; k++) { printf("%s%.0f", k ? "," : "", (double)rp_mag[k]); }
            printf("],\"motion\":[");
            for (int k = 0; k < RADAR_NBINS; k++) { printf("%s%.1f", k ? "," : "", (double)rp_motion[k]); }
            printf("]}\r\n");
        } else if (argc == 3 && !strcmp(argv[1], "thr")) {
            char *e; float v = strtof(argv[2], &e);
            if (e == argv[2] || *e || !isfinite(v) || v <= 0.0f || v > 1000.0f) { err("thr must be a number in (0, 1000]"); return; }
            radar_snr_thr = v; ok("radar thr");
        } else if (argc == 3 && !strcmp(argv[1], "hold")) {
            char *e; unsigned long v = strtoul(argv[2], &e, 10);
            if (e == argv[2] || *e || v > 600000ul) { err("hold must be 0..600000 ms"); return; }
            radar_hold_ms = (uint32_t)v; ok("radar hold");
        } else {
            printf("{\"radar\":\"BGT60TR13C\",\"preset\":\"presence\",\"fps\":10,\"bin_m\":%.4f,\"max_m\":%.1f,"
                   "\"thr\":%.1f,\"hold_ms\":%lu,\"frames\":%lu,\"errors\":%lu,\"spi_timeouts\":%lu,\"spi_overflows\":%lu,\"stalls\":%lu,\"recoveries\":%lu,\"live\":%s}\r\n",
                   (double)RADAR_BIN_M, (double)(RADAR_BIN_M * RADAR_NBINS), (double)radar_snr_thr,
                   (unsigned long)radar_hold_ms, (unsigned long)radar_frames, (unsigned long)radar_errors,
                   (unsigned long)radar_timeouts, (unsigned long)radar_overflows, (unsigned long)radar_stalls,
                   (unsigned long)radar_recoveries, radar_live() ? "true" : "false");
        }
    } else if (!strcmp(c, "mag")) {
        cmd_mag(argc, argv);
    } else if (!strcmp(c, "i2cscan")) {
        sht40_settle();   /* a busy SHT40 would not ACK */
        printf("{\"i2c\":[");
        bool first = true;
        for (uint8_t a = 0x08; a < 0x78; a++) {
            if (i2c_probe(a)) { printf("%s\"0x%02x\"", first ? "" : ",", a); first = false; }
        }
        printf("]}\r\n");
    } else if (!strcmp(c, "i2cr") && argc == 4) {
        sht40_settle();
        uint8_t addr = (uint8_t)strtoul(argv[1], NULL, 16), reg = (uint8_t)strtoul(argv[2], NULL, 16);
        int n = atoi(argv[3]);
        uint8_t buf[64];
        if (n < 1 || n > 64) { err("n must be 1..64"); return; }
        if (!reg_read(addr, reg, buf, (uint16_t)n)) { err("i2c read failed"); return; }
        printf("{\"addr\":\"0x%02x\",\"reg\":\"0x%02x\",\"data\":[", addr, reg);
        for (int i = 0; i < n; i++) { printf("%s%u", i ? "," : "", buf[i]); }
        printf("]}\r\n");
    } else if (!strcmp(c, "i2cw") && argc >= 4) {
        sht40_settle();
        uint8_t addr = (uint8_t)strtoul(argv[1], NULL, 16), reg = (uint8_t)strtoul(argv[2], NULL, 16);
        uint8_t buf[8];
        int n = argc - 3;
        if (n > 8) { err("max 8 bytes"); return; }
        for (int i = 0; i < n; i++) { buf[i] = (uint8_t)strtoul(argv[3 + i], NULL, 16); }
        if (!reg_write(addr, reg, buf, (uint16_t)n)) { err("i2c write failed"); return; }
        ok("i2cw");
    } else if (!strcmp(c, "echo") && argc == 2) {
        echo = atoi(argv[1]) != 0;
        ok("echo");
    } else if (!strcmp(c, "reset")) {
        ok("reset");
        Cy_SysLib_Delay(20);
        NVIC_SystemReset();
    } else {
        err("unknown command (try help)");
    }
}

/* ------------------------------------------------------------------ main */
static void shell_task(void *arg)
{
    (void)arg;

    __enable_irq();
    init_retarget_io();


    rgb_set(false, false, false);
    led_set(1, 0);
    led_set(2, 0);

    /* Hold the radar in reset until "radar on". Otherwise a radar configured by a previous firmware keeps
     * transmitting (and drawing power) across MCU resets. */
    Cy_GPIO_Pin_FastInit(CYBSP_RADAR_RESET_PORT, CYBSP_RADAR_RESET_PIN, CY_GPIO_DM_STRONG_IN_OFF, 0u, HSIOM_SEL_GPIO);

    i2c_init();
    bmi_ok = i2c_ok && bmi270_setup();
    if (i2c_ok) { (void)dps368_init(); }
    mic_ok = mic_init();
    /* BMM350 on the I3C controller (CM33 only; the CM55 must never touch I3C). Failure is tolerated
     * (bmm350:false); there is no automatic retry because the PDL I3C CCCs can block ~5 s each. */
    (void)mag_init();
    /* Radar is opt-in ("radar on") to save power and CPU. (The old "freeze" with radar on was an SPI driver hang, fixed in radar_fifo_read.) */

    /* Start the CM55 (idle in this firmware; keeps the standard 3-project boot flow). */
    Cy_SysEnableCM55(MXCM55, CM55_APP_BOOT_ADDR, CM55_BOOT_WAIT_TIME_USEC);

    printf("\r\n");
    cmd_info();

    for (;;)
    {
        /* Framing error / RX FIFO overflow (glitch, wrong host rate, burst too long): count it, clear it and
         * mark the line being received as bad. The bad byte (BSP: dropOnFrameError=false) and the rest of its
         * line may still be in the FIFO, so the line is dropped at its terminator, never executed. */
        if (rx_check_errors()) { rx_bad = true; }
        while (Cy_SCB_UART_GetNumInRxFifo(CYBSP_DEBUG_UART_HW) > 0) {
            char ch = (char)Cy_SCB_UART_Get(CYBSP_DEBUG_UART_HW);
            if (rx_check_errors()) { rx_bad = true; }
            if (ch == '\r' || ch == '\n') {
                if (rx_bad) {
                    rx_len = 0;   /* corrupted or spliced line: drop it; the next line starts clean */
                    rx_bad = false;
                } else if (rx_len) {
                    if (echo) { printf("\r\n"); }
                    rx_line[rx_len] = '\0';
                    rx_len = 0;   /* before dispatch: a baud switch inside may clear it again */
                    if (baud_pending) { baud_pending_line(rx_line); }
                    else { handle(rx_line); }
                }
            } else if ((ch == 0x08 || ch == 0x7F) && rx_len) {
                rx_len--;
                if (echo) { printf("\b \b"); fflush(stdout); }
            } else if (rx_len < sizeof(rx_line) - 1 && ch >= 0x20) {
                rx_line[rx_len++] = ch;
                if (echo) { putchar(ch); fflush(stdout); }
            }
        }

        if (baud_pending && (millis() - baud_t0) >= BAUD_CONFIRM_MS) { baud_revert(); }

        /* link watchdog (see BAUD_FE_MAX) */
        if (rx_frame_errors != baud_fe_seen) {
            uint32_t n = rx_frame_errors - baud_fe_seen, t = millis();
            baud_fe_seen = rx_frame_errors;
            if (debug_uart_baud() != BAUD_DEFAULT) {
                /* While streaming, the loop spends most of its time in emit_sensors(); the sticky error bit
                 * then turns a whole burst of bad bytes into one count. So the first framing error at a fast
                 * rate stops the stream: the loop goes back to fast polling and the next bad bytes count
                 * one by one. A real host notices the silence and restarts the stream. */
                stream_period = 0;
                if ((t - baud_fe_t0) > BAUD_FE_WINDOW_MS) { baud_fe_t0 = t; baud_fe_n = 0; }
                baud_fe_n += n;
                if (baud_fe_n >= BAUD_FE_MAX) {
                    baud_fe_n = 0;
                    baud_fe_reverts++;
                    stream_period = 0;
                    baud_revert();
                }
            }
        }

        sht40_poll();    /* collect a finished SHT40 measurement (never blocks) */
        radar_poll();

        uint32_t now = millis();
        mag_poll(now);   /* calibration sampling only (every ~25 ms while "mag cal" runs) */
        if (stream_period && (int32_t)(now - stream_next) >= 0) {
            stream_next += stream_period;
            if ((int32_t)(now - stream_next) > (int32_t)(5u * stream_period)) { stream_next = now + stream_period; }
            emit_sensors(stream_what, false);
        }
        vTaskDelay(1);
    }
}


int main(void)
{
    if (CY_RSLT_SUCCESS != cybsp_init()) { handle_app_error(); }
    wifi_results = xQueueCreate(32, sizeof(cy_wcm_scan_result_t));
    if (wifi_results &&
        xTaskCreate(wifi_worker, "wifi", 2048, NULL, tskIDLE_PRIORITY + 1, &wifi_task) != pdPASS) {
        wifi_task = NULL;
    }
    if (xTaskCreate(shell_task, "shell", 2048, NULL, tskIDLE_PRIORITY + 2, NULL) == pdPASS) {
        vTaskStartScheduler();
    }
    handle_app_error();
}
