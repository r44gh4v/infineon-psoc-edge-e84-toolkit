/*******************************************************************************
* mag.c: BMM350 magnetometer over the PSE84 I3C controller (PDL), for e84-shell
*
* I3C glue modelled on Infineon sensor-orientation-bmm350 release-v1.1.0
* (COMPONENT_BMM350_I3C/mtb_bmm350.c), with the corrections from
* research/05-e84-shell-roadmap-plans.md ("Corrected plan"):
*   - broadcast RSTDAA is non-fatal (followed by Cy_I3C_Resume on error);
*   - Cy_I3C_ControllerAttachI3CDevice performs SETDASA and assigns the
*     dynamic address; ENTDAA is only a (non-fatal) fallback;
*   - no Detach after a broadcast RSTDAA: the PDL already cleared its tables,
*     so re-Attach with the same struct;
*   - the soft reset is done here (Bosch's bmm350_init no longer does it, see
*     bmm350/README.md), with its own 24 ms wait, then the address is re-assigned;
*   - a full re-init resets the I3C controller and its context (DeInit/Init/Enable).
*
* Blocking: every wait written here is bounded (MAG_XFER_TIMEOUT_US per transfer).
* Steady-state register reads/writes use only interrupt-driven Cy_I3C_ControllerWrite/
* Read plus that bounded completion poll (no Cy_I3C_ControllerWriteByte, which busy-
* polls for up to ~5 s). Exception: Cy_I3C_ControllerWrite/Read themselves reset the
* TX/RX FIFO first and spin on that for up to MAX_I3C_TRANSACTION_TIMEOUT (~5 s) if
* the controller hangs; a CY_I3C_TIMEOUT from the PDL leaves its context non-idle, so
* mag_ok is cleared and only "mag init" recovers. The PDL CCC / SETDASA / ENTDAA paths
* also spin internally for up to ~5 s each, so mag_init() is only run at boot and on
* the explicit "mag init" command, never periodically.
*******************************************************************************/
#include "mag.h"
#include "cybsp.h"
#include "bmm350.h"
#include <string.h>
#include <math.h>

/* ---------------------------------------------------------------- axis map
 * Maps the BMM350 sensor axes into the BMI270 accelerometer frame used for tilt compensation:
 *   m_bmi[i] = MAG_AXIS_SIGN[i] * m_sensor[MAG_AXIS_MAP[i]]
 * BMI270 frame as used here: x forward, y left, z up (accelerometer reads +g on z when flat, face up).
 * mag_heading() converts BOTH the accelerometer and this remapped field from that frame into the NED
 * frame AN4248 expects (fixed, not configurable). Only the BMM350-to-BMI270 table below is unknown.
 * TODO(bench): the BMM350-vs-BMI270 orientation on the KIT_PSE84_AI PCB is UNKNOWN. The default
 * below is the identity and has NOT been validated. Measure it on the bench so that the remapped
 * field is in the BMI270 frame (x forward, y left, z up): a flat 360-degree clockwise rotation must
 * give a heading that increases (east = 90), and a 30-degree nose-down/roll tilt must change the
 * heading by only a few degrees after calibration. Only then trust "heading"/"tilt_ok". */
static const uint8_t MAG_AXIS_MAP[3]  = { 0U, 1U, 2U };
static const float   MAG_AXIS_SIGN[3] = { 1.0f, 1.0f, 1.0f };

#define MAG_XFER_TIMEOUT_US   (10000U)   /* per transfer completion poll, as in mtb_bmm350.c */
#define MAG_DAA_SETTLE_US     (1000U)
#define MAG_MAX_WRITE_LEN     (32U)
#define MAG_I3C_IRQ_PRIORITY  (4U)
/* I3C ISR priority 4 (lower urgency than radar SPI = 2 and PDM = 3, of 0..7 with 3 priority bits):
 * every I3C transfer is started by the main loop, which then polls for completion with a bounded
 * wait, so completion latency only delays that one read. The PDM FIFO (16 kHz, overflow if not
 * drained) and the radar SPI must never wait behind I3C, and the PDL controller ISR can itself spin
 * (FIFO/queue resets after an abort), so I3C is placed below both. */

static cy_stc_i3c_context_t i3c_ctx;
static cy_stc_i3c_device_t  mag_dev;
static struct bmm350_dev    bmm;
static bool                 i3c_started = false;
static mag_status_t         st = { .cal_scl = { 1.0f, 1.0f, 1.0f } };   /* no calibration = identity */
static uint32_t             cal_t0 = 0, cal_next = 0;

static void i3c_isr(void) { Cy_I3C_Interrupt(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx); }

static void mag_delay_us(uint32_t us, void *p)
{
    (void)p;
    if (us >= 1000U) { Cy_SysLib_Delay(us / 1000U); us %= 1000U; }
    if (us) { Cy_SysLib_DelayUs((uint16_t)us); }
}

static void i3c_fail(void)
{
    st.i3c_errors++;
    Cy_I3C_Resume(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);   /* the PDL leaves the controller halted after an error */
}

/* Error from a PDL transfer-start call. CY_I3C_TIMEOUT means the PDL already spun ~5 s and left the
 * context non-idle (every later transfer would return NOT_READY), so mark the sensor down: only a
 * full mag_init() (controller DeInit/Init) recovers it. */
static void i3c_call_fail(cy_en_i3c_status_t r)
{
    if (r == CY_I3C_TIMEOUT) { st.i3c_timeouts++; st.ok = false; }
    i3c_fail();
}

/* Bounded wait for an interrupt-driven transfer. Success only if it ended exactly in 'expect'
 * (BUSY cleared, no HALT/ABORT flag). On timeout the transfer is aborted (non-blocking request). */
static bool i3c_wait(uint32_t expect)
{
    for (uint32_t t = 0; t < MAG_XFER_TIMEOUT_US; t++) {
        uint32_t s = Cy_I3C_GetBusStatus(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);
        if (0UL == (s & CY_I3C_CONTROLLER_BUSY)) {
            if (s == expect) { return true; }
            i3c_fail();
            return false;
        }
        Cy_SysLib_DelayUs(1U);
    }
    st.i3c_timeouts++;
    Cy_I3C_ControllerAbortTransfer(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);
    i3c_fail();
    return false;
}

/* SensorAPI read callback: register address as a 1-byte interrupt-driven private write (same SDAP/TOC
 * framing as Cy_I3C_ControllerWriteByte, but with our bounded wait instead of the PDL's ~5 s busy
 * poll), then a private read with toc = true. 'len' already includes the API's 2 dummy bytes. */
static BMM350_INTF_RET_TYPE mag_i3c_read(uint8_t reg, uint8_t *d, uint32_t len, void *p)
{
    (void)p;
    if ((d == NULL) || (len == 0U) || (mag_dev.dynamicAddress == 0U)) { return BMM350_E_COM_FAIL; }
    uint8_t r = reg;
    cy_stc_i3c_controller_xfer_config_t w = {
        .targetAddress = mag_dev.dynamicAddress, .buffer = &r, .bufferSize = 1U, .toc = true
    };
    cy_en_i3c_status_t rs = Cy_I3C_ControllerWrite(CYBSP_I3C_CONTROLLER_HW, &w, &i3c_ctx);
    if (CY_I3C_SUCCESS != rs) { i3c_call_fail(rs); return BMM350_E_COM_FAIL; }
    if (!i3c_wait(CY_I3C_CONTROLLER_I3C_SDR_WR_XFER)) { return BMM350_E_COM_FAIL; }
    cy_stc_i3c_controller_xfer_config_t x = {
        .targetAddress = mag_dev.dynamicAddress, .buffer = d, .bufferSize = len, .toc = true
    };
    rs = Cy_I3C_ControllerRead(CYBSP_I3C_CONTROLLER_HW, &x, &i3c_ctx);
    if (CY_I3C_SUCCESS != rs) { i3c_call_fail(rs); return BMM350_E_COM_FAIL; }
    return i3c_wait(CY_I3C_CONTROLLER_I3C_SDR_RD_XFER) ? BMM350_INTF_RET_SUCCESS : BMM350_E_COM_FAIL;
}

/* SensorAPI write callback: one private write of [reg | data...] with toc = false. */
static BMM350_INTF_RET_TYPE mag_i3c_write(uint8_t reg, const uint8_t *d, uint32_t len, void *p)
{
    (void)p;
    uint8_t buf[MAG_MAX_WRITE_LEN + 1U];
    if ((d == NULL) || (len == 0U) || (len > MAG_MAX_WRITE_LEN) || (mag_dev.dynamicAddress == 0U)) {
        return BMM350_E_COM_FAIL;
    }
    buf[0] = reg;
    memcpy(&buf[1], d, len);
    cy_stc_i3c_controller_xfer_config_t x = {
        .targetAddress = mag_dev.dynamicAddress, .buffer = buf, .bufferSize = len + 1U, .toc = false
    };
    cy_en_i3c_status_t rs = Cy_I3C_ControllerWrite(CYBSP_I3C_CONTROLLER_HW, &x, &i3c_ctx);
    if (CY_I3C_SUCCESS != rs) { i3c_call_fail(rs); return BMM350_E_COM_FAIL; }
    return i3c_wait(CY_I3C_CONTROLLER_I3C_SDR_WR_XFER) ? BMM350_INTF_RET_SUCCESS : BMM350_E_COM_FAIL;
}

/* (Re)start the I3C controller with a fresh context. */
static bool i3c_start(void)
{
    if (i3c_started) {
        NVIC_DisableIRQ(CYBSP_I3C_CONTROLLER_IRQ);
        Cy_I3C_DeInit(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);    /* disables the block, clears DAT + slots */
        i3c_started = false;
    }
    memset(&i3c_ctx, 0, sizeof(i3c_ctx));
    if (CY_I3C_SUCCESS != Cy_I3C_Init(CYBSP_I3C_CONTROLLER_HW, &CYBSP_I3C_CONTROLLER_config, &i3c_ctx)) { return false; }
    const cy_stc_sysint_t irq = { .intrSrc = CYBSP_I3C_CONTROLLER_IRQ, .intrPriority = MAG_I3C_IRQ_PRIORITY };
    if (CY_SYSINT_SUCCESS != Cy_SysInt_Init(&irq, i3c_isr)) { return false; }
    NVIC_EnableIRQ(CYBSP_I3C_CONTROLLER_IRQ);
    Cy_I3C_Enable(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);
    i3c_started = true;
    return true;
}

/* Broadcast RSTDAA. Non-fatal: on a cold boot, or while the BMM350 is still in I2C mode, the CCC can fail. */
static void i3c_rstdaa(void)
{
    cy_stc_i3c_ccc_payload_t pl = { .len = 0U, .data = NULL };
    cy_stc_i3c_ccc_cmd_t cmd = { .cmd = (uint8_t)CY_I3C_CCC_RSTDAA(true), .dbp = false, .db = 0U,
                                 .data = &pl, .address = CY_I3C_BROADCAST_ADDR };
    if (CY_I3C_SUCCESS != Cy_I3C_SendCCCCmd(CYBSP_I3C_CONTROLLER_HW, &cmd, &i3c_ctx)) { i3c_fail(); }
    Cy_SysLib_DelayUs(MAG_DAA_SETTLE_US);
}

/* Assign the dynamic address: Attach (SETDASA from static 0x15), then ENTDAA as a harmless fallback. */
static bool i3c_address(void)
{
    cy_en_i3c_status_t r = Cy_I3C_ControllerAttachI3CDevice(CYBSP_I3C_CONTROLLER_HW, &mag_dev, &i3c_ctx);
    if (r == CY_I3C_CONTROLLER_FREE_ADDR_UNAVAIL) {
        /* The previous address is still booked (RSTDAA failed): let the PDL pick a free one. */
        mag_dev.dynamicAddress = 0U;
        r = Cy_I3C_ControllerAttachI3CDevice(CYBSP_I3C_CONTROLLER_HW, &mag_dev, &i3c_ctx);
    }
    if (r != CY_I3C_SUCCESS) { i3c_fail(); }
    /* ENTDAA: with SETDASA done, nobody should answer (broadcast NACK is expected and fine). */
    if (CY_I3C_SUCCESS != Cy_I3C_ControllerStartEntDaa(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx)) {
        Cy_I3C_Resume(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);
    }
    if (r != CY_I3C_SUCCESS) {
        /* SETDASA failed: use whatever ENTDAA assigned, if it found exactly one I3C target. */
        cy_stc_i3c_device_t list[CY_I3C_MAX_DEVS];
        uint32_t n = Cy_I3C_GetI3CDeviceCount(CYBSP_I3C_CONTROLLER_HW, &i3c_ctx);
        mag_dev.dynamicAddress = 0U;
        if ((n == 1U) &&
            (CY_I3C_SUCCESS == Cy_I3C_ControllerGetI3CDevices(CYBSP_I3C_CONTROLLER_HW, list, &i3c_ctx))) {
            mag_dev.dynamicAddress = list[0].dynamicAddress;
        }
    }
    Cy_SysLib_DelayUs(MAG_DAA_SETTLE_US);
    return mag_dev.dynamicAddress != 0U;
}

static bool mag_fail(int32_t code)
{
    st.ok = false;
    st.init_fails++;
    st.last_init_err = code;
    return false;
}

bool mag_init(void)
{
    st.ok = false;
    st.chip_id = 0U;
    st.consecutive_errors = 0U;
    if (!i3c_start()) { return mag_fail(-100); }

    memset(&mag_dev, 0, sizeof(mag_dev));
    mag_dev.staticAddress = MAG_STATIC_ADDR;
    mag_dev.dynamicAddress = 0U;               /* let the PDL choose a free address */

    memset(&bmm, 0, sizeof(bmm));
    bmm.intf_ptr = NULL;
    bmm.read = mag_i3c_read;
    bmm.write = mag_i3c_write;
    bmm.delay_us = mag_delay_us;
    bmm.mraw_override = NULL;

    /* 1) clean addressing state, assign an address */
    i3c_rstdaa();
    if (!i3c_address()) { st.dyn_addr = 0U; return mag_fail(-101); }

    /* 2) explicit soft reset over I3C (removed from bmm350_init). Its result is not checked: the
     *    sensor may drop off the bus mid-transfer. It loses its dynamic address, so re-address after. */
    uint8_t cmd = BMM350_CMD_SOFTRESET;
    (void)bmm350_set_regs(BMM350_REG_CMD, &cmd, 1U, &bmm);
    mag_delay_us(BMM350_SOFT_RESET_DELAY, NULL);   /* 24 ms */

    /* 3) re-address: broadcast RSTDAA, re-Attach with the same struct (no Detach), ENTDAA fallback */
    i3c_rstdaa();
    if (!i3c_address()) { st.dyn_addr = 0U; return mag_fail(-102); }
    st.dyn_addr = mag_dev.dynamicAddress;

    /* 4) Bosch init (chip id, OTP, magnetic reset), then 100 Hz / AVG 4 (the maximum averaging the
     *    API allows at 100 Hz), XYZ on, normal mode. bmm350_init already did a magnetic reset. */
    int8_t r = bmm350_init(&bmm);
    st.chip_id = bmm.chip_id;
    if (r != BMM350_OK) { return mag_fail(r); }
    if (bmm.chip_id != BMM350_CHIP_ID) { return mag_fail(BMM350_E_DEV_NOT_FOUND); }
    r = bmm350_set_odr_performance(BMM350_DATA_RATE_100HZ, BMM350_AVERAGING_4, &bmm);
    if (r == BMM350_OK) { r = bmm350_enable_axes(BMM350_X_EN, BMM350_Y_EN, BMM350_Z_EN, &bmm); }
    if (r == BMM350_OK) { r = bmm350_set_powermode(BMM350_NORMAL_MODE, &bmm); }
    if (r != BMM350_OK) { return mag_fail(r); }

    st.ok = true;
    st.inits++;
    st.last_init_err = 0;
    return true;
}

/* Compensated sensor-frame sample; counts errors, clears ok after MAG_FAIL_LIMIT in a row. */
static bool mag_sample(float s[3], float *temp)
{
    if (!st.ok) { return false; }
    struct bmm350_mag_temp_data d;
    st.reads++;
    if (BMM350_OK != bmm350_get_compensated_mag_xyz_temp_data(&d, &bmm) ||
        !isfinite(d.x) || !isfinite(d.y) || !isfinite(d.z)) {
        st.read_errors++;
        if (++st.consecutive_errors >= MAG_FAIL_LIMIT) { st.ok = false; }   /* recover with "mag init" */
        return false;
    }
    st.consecutive_errors = 0U;
    s[0] = d.x; s[1] = d.y; s[2] = d.z;
    if (temp) { *temp = d.temperature; }
    if (st.cal_active) {
        for (int i = 0; i < 3; i++) {
            if (s[i] < st.cal_min[i]) { st.cal_min[i] = s[i]; }
            if (s[i] > st.cal_max[i]) { st.cal_max[i] = s[i]; }
        }
        st.cal_n++;
    }
    return true;
}

bool mag_read(float m[3], float *temp)
{
    float s[3], c[3];
    if (!mag_sample(s, temp)) { return false; }
    for (int i = 0; i < 3; i++) { c[i] = (s[i] - st.cal_off[i]) * st.cal_scl[i]; }
    for (int i = 0; i < 3; i++) { m[i] = MAG_AXIS_SIGN[i] * c[MAG_AXIS_MAP[i]]; }
    return true;
}

bool mag_heading(const float m[3], const float *acc, float *heading, bool *tilt_ok)
{
    const float rad2deg = 57.2957795f;
    /* BMI270 frame (x fwd, y left, z up; acc = specific force, +g on z when flat) -> NED-style frame
     * for AN4248: acc (-x, y, z), mag (x, -y, -z). This makes the right-handed AN4248 formulas valid
     * for a z-up specific-force accelerometer (checked numerically: 0 deg error at +-30 deg tilt). */
    const float m0 = m[0], m1 = -m[1], m2 = -m[2];
    float bfx = m0, bfy = -m1;                /* untilted: heading = atan2(m_y, m_x) in the BMI frame */
    *tilt_ok = false;
    if (acc != NULL) {
        const float a0 = -acc[0], a1 = acc[1], a2 = acc[2];
        float g = sqrtf(a0 * a0 + a1 * a1 + a2 * a2);
        if (g > 0.8f * 9.80665f && g < 1.2f * 9.80665f) {
            /* NXP AN4248 eq. 13/15/22: roll phi, pitch theta from the accelerometer, then de-rotate. */
            float phi = atan2f(a1, a2);
            float sp = sinf(phi), cp = cosf(phi);
            float theta = atan2f(-a0, a1 * sp + a2 * cp);
            float st_ = sinf(theta), ct = cosf(theta);
            bfx = m0 * ct + m1 * st_ * sp + m2 * st_ * cp;
            bfy = m2 * sp - m1 * cp;
            *tilt_ok = true;
        }
    }
    if ((bfx * bfx + bfy * bfy) < 1e-6f) { return false; }
    float h = atan2f(bfy, bfx) * rad2deg;
    if (h < 0.0f) { h += 360.0f; }
    if (h >= 360.0f) { h -= 360.0f; }
    *heading = h;
    return true;
}

void mag_poll(uint32_t now)
{
    if (!st.cal_active) { return; }
    if ((now - cal_t0) >= MAG_CAL_TIMEOUT_MS) {
        float sp[3];
        (void)mag_cal_stop(sp);          /* result saved in st.cal_last_*, reported by "mag cal stop" */
        st.cal_auto_stopped = true;
        return;
    }
    if ((int32_t)(now - cal_next) < 0) { return; }
    cal_next = now + MAG_CAL_PERIOD_MS;
    float s[3], t;
    (void)mag_sample(s, &t);     /* min/max are updated inside */
}

bool mag_cal_start(uint32_t now)
{
    if (!st.ok) { return false; }
    for (int i = 0; i < 3; i++) { st.cal_min[i] = 1e9f; st.cal_max[i] = -1e9f; }
    st.cal_n = 0U;
    st.cal_auto_stopped = false;
    st.cal_active = true;
    cal_t0 = now;
    cal_next = now;
    return true;
}

bool mag_cal_stop(float span[3])
{
    st.cal_active = false;
    float r[3], ravg = 0.0f;
    bool good = st.cal_n > 0U;
    for (int i = 0; i < 3; i++) {
        span[i] = (st.cal_n > 0U) ? (st.cal_max[i] - st.cal_min[i]) : 0.0f;
        if (span[i] < MAG_CAL_MIN_SPAN_UT) { good = false; }
        r[i] = span[i] * 0.5f;
        ravg += r[i] / 3.0f;
    }
    st.cal_last_ok = good;
    memcpy(st.cal_last_span, span, sizeof st.cal_last_span);
    st.cal_auto_stopped = false;
    if (!good) { return false; }
    for (int i = 0; i < 3; i++) {
        st.cal_off[i] = (st.cal_max[i] + st.cal_min[i]) * 0.5f;   /* hard iron */
        st.cal_scl[i] = ravg / r[i];                              /* diagonal soft iron */
    }
    st.cal_valid = true;
    return true;
}

void mag_cal_clear(void)
{
    st.cal_active = false;
    st.cal_valid = false;
    st.cal_auto_stopped = false;
    st.cal_n = 0U;
    for (int i = 0; i < 3; i++) { st.cal_off[i] = 0.0f; st.cal_scl[i] = 1.0f; }
}

void mag_cal_ack_auto_stop(void) { st.cal_auto_stopped = false; }

const mag_status_t *mag_status(void) { return &st; }
