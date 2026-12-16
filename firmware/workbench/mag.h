/*******************************************************************************
* mag.h: BMM350 magnetometer (I3C) for e84-shell
*
* Bosch BMM350 on the dedicated I3C controller (P3.0 SCL / P3.1 SDA, static
* address 0x15), driven by the vendored Bosch SensorAPI (proj_cm33_ns/bmm350)
* through PDL I3C calls. Polled, ODR 100 Hz, AVG 4, normal mode.
*
* BLOCKING WARNING: mag_init() runs PDL CCC / SETDASA / ENTDAA calls that each
* spin internally for up to MAX_I3C_TRANSACTION_TIMEOUT (5,000,000 x 1 us, about
* 5 s) when the bus misbehaves. Because the shell is a bare-metal loop, there is
* deliberately NO automatic periodic re-init: mag_init() runs once at boot
* (failure tolerated) and again only on the explicit "mag init" command.
* Steady-state register reads/writes wait at most MAG_XFER_TIMEOUT_US for completion,
* EXCEPT for the PDL's internal TX/RX FIFO-reset spin inside Cy_I3C_ControllerWrite/
* Read, which can take up to MAX_I3C_TRANSACTION_TIMEOUT (~5 s) if the controller
* hangs. Such a PDL timeout clears mag_ok; recover with "mag init".
*******************************************************************************/
#ifndef MAG_H
#define MAG_H

#include <stdbool.h>
#include <stdint.h>

#define MAG_STATIC_ADDR     (0x15U)
#define MAG_ODR_HZ          (100U)
#define MAG_AVG             (4U)
#define MAG_FAIL_LIMIT      (3U)        /* consecutive read failures before mag_ok = false */
#define MAG_CAL_PERIOD_MS   (25U)       /* calibration sampling period in the main loop */
#define MAG_CAL_TIMEOUT_MS  (60000U)    /* calibration auto-stop */
#define MAG_CAL_MIN_SPAN_UT (20.0f)     /* each axis must swing at least this much */

typedef struct {
    bool     ok;                 /* sensor initialised and answering */
    uint8_t  chip_id;
    uint8_t  dyn_addr;           /* I3C dynamic address (0 = none) */
    uint32_t inits, init_fails;  /* mag_init() attempts that succeeded / failed */
    int32_t  last_init_err;      /* last init error code (0 = none) */
    uint32_t reads, read_errors, consecutive_errors;
    uint32_t i3c_errors;         /* low-level I3C transfer errors (each triggers Cy_I3C_Resume) */
    uint32_t i3c_timeouts;       /* transfers not done within MAG_XFER_TIMEOUT_US, or PDL CY_I3C_TIMEOUT */
    /* calibration (in RAM, sensor frame, applied before the axis remap) */
    bool     cal_active, cal_valid;
    uint32_t cal_n;
    float    cal_off[3], cal_scl[3];
    float    cal_min[3], cal_max[3];
    /* result of the last stop (manual or 60 s auto-stop), reported by "mag cal stop" after an auto-stop */
    bool     cal_auto_stopped, cal_last_ok;
    float    cal_last_span[3];
} mag_status_t;

/* Full (re)initialisation: I3C controller reset + address assignment + BMM350 init/config.
 * May block for several seconds if the I3C bus is faulty (see the header comment). */
bool mag_init(void);

/* One polled read. m[] = hard/soft-iron corrected field in uT, remapped into the BMI270 frame
 * (see MAG_AXIS_MAP / MAG_AXIS_SIGN in mag.c). temp in degC. False on error (counted). */
bool mag_read(float m[3], float *temp);

/* Heading in degrees [0, 360) from a mag vector in the BMI270 frame. acc (m/s^2, BMI270 frame)
 * may be NULL; then, or when |acc| is not 0.8..1.2 g, the untilted heading is returned and
 * *tilt_ok = false. Returns false if the horizontal field is too small to give a heading. */
bool mag_heading(const float m[3], const float *acc, float *heading, bool *tilt_ok);

/* Main-loop hook: samples for calibration every MAG_CAL_PERIOD_MS while it is active (non-blocking
 * apart from one bounded register read) and auto-stops after MAG_CAL_TIMEOUT_MS. */
void mag_poll(uint32_t now_ms);

bool mag_cal_start(uint32_t now_ms);
/* Stops collecting. Returns true and updates offsets/scales if every axis spanned >= MAG_CAL_MIN_SPAN_UT;
 * otherwise keeps the previous calibration. span[] receives the measured spans. */
bool mag_cal_stop(float span[3]);
void mag_cal_clear(void);
/* Clears cal_auto_stopped once the auto-stop result has been reported. */
void mag_cal_ack_auto_stop(void);

const mag_status_t *mag_status(void);

#endif /* MAG_H */
