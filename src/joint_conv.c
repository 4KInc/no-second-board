#include "joint_conv.h"

static int64_t div_round(int64_t num, int64_t den)
{
    if (den < 0) {
        num = -num;
        den = -den;
    }
    return num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
}

bool joint_cal_valid(const struct joint_cal *c)
{
    int32_t draw = c->raw_b - c->raw_a;
    int32_t ddeg = c->mdeg_b - c->mdeg_a;
    if (draw < 0)
        draw = -draw;
    if (ddeg < 0)
        ddeg = -ddeg;
    return draw >= 500 && ddeg >= 10000; /* >= ~60 mV and >= 10 degrees apart */
}

int32_t joint_raw_to_mdeg(const struct joint_cal *c, int32_t raw)
{
    int64_t num = (int64_t)(raw - c->raw_a) * (c->mdeg_b - c->mdeg_a);
    return (int32_t)(c->mdeg_a + div_round(num, c->raw_b - c->raw_a));
}

uint8_t pca_prescale(uint32_t osc_hz, uint32_t pwm_hz)
{
    int64_t p = div_round((int64_t)osc_hz, 4096ll * pwm_hz) - 1;
    if (p < 3)
        p = 3;
    if (p > 255)
        p = 255;
    return (uint8_t)p;
}

uint16_t pca_counts_for_us(uint32_t us, uint32_t osc_hz, uint8_t prescale)
{
    /* One count lasts (prescale + 1) / osc seconds. */
    int64_t c = div_round((int64_t)us * osc_hz, (int64_t)(prescale + 1u) * 1000000);
    if (c > 4095)
        c = 4095;
    return (uint16_t)c;
}

uint32_t servo_us_for_mdeg(int32_t mdeg, uint32_t us_min, uint32_t us_max)
{
    if (mdeg < 0)
        mdeg = 0;
    if (mdeg > 180000)
        mdeg = 180000;
    return (uint32_t)(us_min + div_round((int64_t)(us_max - us_min) * mdeg, 180000));
}

int32_t ina219_shunt_to_ma(int16_t raw, uint32_t shunt_mohm)
{
    /* uV / mOhm = mA */
    return (int32_t)div_round((int64_t)raw * 10, shunt_mohm);
}
