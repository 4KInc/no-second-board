/*
 * The joint's three I2C chips on one bus, through the restart-proof I2C client:
 *
 *   PCA9685  servo PWM (50 Hz). Its OE pin belongs to the watchdog, not to us.
 *   ADS1115  servo feedback pot, continuous 860 SPS, read every sample.
 *   INA219   servo supply current (optional: address 0 disables it).
 *
 * After the bus driver restarts (the client reconnects) or any transfer to a
 * required chip fails, every chip is configured again before the next sample.
 * A PCA9685 that is already running at the right rate is not put to sleep, so
 * a reconfiguration never interrupts the servo's pulses.
 *
 * Address clash: PCA9685 and INA219 both default to 0x40. Bridge the INA219's
 * A0 pad (-> 0x41, the default here) or change either with the options below.
 */
#ifndef JOINT_HW_H
#define JOINT_HW_H

#include "i2c_bus.h"
#include "joint_conv.h"
#include "os.h"

#include <stdbool.h>
#include <stdint.h>

#define JOINT_CURRENT_UNKNOWN INT32_MIN /* INA219 absent or unreadable; same as UL_CURRENT_UNKNOWN */
#define JOINT_CAL_PATH_DEFAULT "/data/home/qnxuser/ul/joint.cal"

struct joint_hw_cfg {
    const char *bus;          /* -b  OS_I2C_DEFAULT_BUS (/dev/i2c1 on QNX, /dev/i2c-1 on Linux) */
    unsigned pca_addr;        /* -P  0x40 */
    unsigned ads_addr;        /* -A  0x48 */
    unsigned ina_addr;        /* -I  0x41, 0 = none */
    unsigned servo_ch;        /* -s  PCA9685 channel 0 */
    unsigned ads_ch;          /* -a  ADS1115 input: AIN0 - AIN1 (ADS_DIFF_01) */
    uint32_t us_min, us_max;  /* -u  600,2400: pulse at 0 and 180 degrees */
    uint32_t pca_osc_hz;      /* -O  25000000 (trim from the analyzer) */
    uint32_t pwm_hz;          /* 50 */
    uint32_t shunt_mohm;      /* -R  100 (0.1 ohm) */
    uint64_t hang_ns;         /* -g  ms: kill the bus driver if a transfer is stuck this long */
    const char *cal_path;     /* -k  calibration file */
    struct joint_cal cal;
};

struct joint_hw {
    struct joint_hw_cfg cfg;
    struct i2c_bus bus;
    bool ready;               /* PCA9685 and ADS1115 configured on this connection */
    bool ina_ok;
    uint64_t ready_reconnects;
    uint8_t prescale;
    int32_t last_counts;      /* last PWM count written, -1 = none since (re)config */
    int32_t last_raw;         /* last ADS1115 count */
    /* counters */
    uint64_t configs, config_fails, ads_fails, ina_fails, pca_writes, pca_fails;
};

void joint_hw_cfg_default(struct joint_hw_cfg *c);
/* Handle one of the options b P A I s a u O R g k. Returns false if `opt` isn't ours
 * or its value is bad. */
bool joint_hw_cfg_option(struct joint_hw_cfg *c, int opt, const char *arg);
#define JOINT_HW_OPTS "b:P:A:I:s:a:u:O:R:g:k:"
#define JOINT_HW_USAGE                                                                            \
    "  -b bus      I2C device (default " OS_I2C_DEFAULT_BUS ")\n"                                              \
    "  -P/-A/-I    PCA9685 / ADS1115 / INA219 address (0x40 / 0x48 / 0x41; -I 0 = no INA219)\n"   \
    "  -s ch       PCA9685 servo channel (0)    -a in  ADS1115 input: 01 = AIN0-AIN1 (default), 0..3 = AINn\n" \
    "  -u min,max  servo pulse at 0 and 180 degrees in us (600,2400)\n"                           \
    "  -O hz       PCA9685 oscillator (25000000)   -R mohm  INA219 shunt (100)\n"                    \
    "  -g ms       kill a hung bus driver after this long (20; 0 = off)\n"                         \
    "  -k file     calibration (" JOINT_CAL_PATH_DEFAULT ")\n"

/* Load "raw_a mdeg_a raw_b mdeg_b" from cfg.cal_path. 1 loaded, 0 missing, -1 invalid. */
int joint_cal_load(struct joint_hw_cfg *c);
int joint_cal_save(const char *path, const struct joint_cal *cal);

/* Open the bus (and start the hang guard). 0 on success. */
int joint_hw_open(struct joint_hw *h, const struct joint_hw_cfg *cfg);
/* Configure the chips if they aren't configured on the current connection.
 * Cheap when they are. Returns h->ready. */
bool joint_hw_ensure(struct joint_hw *h);
/* Newest ADS1115 count and the calibrated angle. False (and not ready) on failure. */
bool joint_hw_read_pos(struct joint_hw *h, int32_t *raw, int32_t *mdeg);
/* Servo current in mA, or JOINT_CURRENT_UNKNOWN. */
int32_t joint_hw_read_current(struct joint_hw *h);
/* Command an angle. Writes the PCA9685 only if the PWM count changes. */
bool joint_hw_set_target(struct joint_hw *h, int32_t mdeg);

#endif
