/*
 * Pure arithmetic for the joint's chips, kept apart from the I2C code so the
 * host unit tests can check it before any board exists.
 *
 *   ADS1115  servo feedback pot -> raw count -> millidegrees (two-point calibration)
 *   PCA9685  millidegrees -> pulse width (us) -> 12-bit PWM count at the real PWM rate
 *   INA219   shunt-voltage register -> milliamps
 */
#ifndef JOINT_CONV_H
#define JOINT_CONV_H

#include <stdbool.h>
#include <stdint.h>

/* Two calibration points: ADC raw count `raw_a` at angle `mdeg_a`, and so on. */
struct joint_cal {
    int32_t raw_a, mdeg_a;
    int32_t raw_b, mdeg_b;
};

/* A calibration is usable if its points are distinct and far enough apart. */
bool joint_cal_valid(const struct joint_cal *c);
/* Linear map from ADC count to millidegrees, rounded to nearest. */
int32_t joint_raw_to_mdeg(const struct joint_cal *c, int32_t raw);

/* PCA9685 PRE_SCALE for a PWM rate: round(osc / (4096 * hz)) - 1, clamped to 3..255. */
uint8_t pca_prescale(uint32_t osc_hz, uint32_t pwm_hz);
/* 12-bit OFF count for a pulse of `us` at the rate the prescale really gives. */
uint16_t pca_counts_for_us(uint32_t us, uint32_t osc_hz, uint8_t prescale);
/* Servo pulse width for an angle: us_min at 0 deg .. us_max at 180 deg, clamped. */
uint32_t servo_us_for_mdeg(int32_t mdeg, uint32_t us_min, uint32_t us_max);

/* INA219 shunt-voltage register (10 uV per count) through `shunt_mohm` -> mA, rounded. */
int32_t ina219_shunt_to_ma(int16_t raw, uint32_t shunt_mohm);

/* Big-endian 16-bit register value (all three chips send MSB first). */
static inline int16_t be16s(const uint8_t *b) { return (int16_t)(((uint16_t)b[0] << 8) | b[1]); }

/* ADS1115 input: 0..3 = AINn against GND; ADS_DIFF_01 = AIN0 - AIN1 (the bench since
 * Dec 10: AIN1 on the servo's own ground, so its return current does not lift the reading). */
#define ADS_DIFF_01 4u

/* ADS1115 config register for continuous reads of input `ch` (above):
 * PGA +-4.096 V (125 uV/count), 860 SPS, comparator off. */
static inline uint16_t ads1115_config(unsigned ch)
{
    unsigned mux = ch == ADS_DIFF_01 ? 0u : 4u + (ch & 3u);
    return (uint16_t)((mux << 12) | (1u << 9) | (0u << 8) | (7u << 5) | 3u);
}

static inline const char *ads1115_input_name(unsigned ch)
{
    static const char *const n[] = { "AIN0", "AIN1", "AIN2", "AIN3", "AIN0-AIN1" };
    return n[ch <= ADS_DIFF_01 ? ch : 0];
}

#endif
