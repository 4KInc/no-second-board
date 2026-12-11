#include "joint_hw.h"
#include "ul_shm.h" /* ul_now_ns */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* PCA9685 registers */
#define PCA_MODE1      0x00
#define PCA_MODE2      0x01
#define PCA_LED0_ON_L  0x06
#define PCA_PRE_SCALE  0xFE
#define PCA_M1_RESTART 0x80
#define PCA_M1_AI      0x20
#define PCA_M1_SLEEP   0x10
#define PCA_M1_ALLCALL 0x01
#define PCA_M2_OUTDRV  0x04
/* ADS1115 registers */
#define ADS_CONV       0x00
#define ADS_CONFIG     0x01
/* INA219 registers */
#define INA_CONFIG     0x00
#define INA_SHUNT      0x01
#define INA_CONFIG_VAL 0x399F /* 32 V range, +-320 mV shunt, 12-bit, continuous (power-on default) */

void joint_hw_cfg_default(struct joint_hw_cfg *c)
{
    memset(c, 0, sizeof(*c));
    c->bus = OS_I2C_DEFAULT_BUS;
    c->pca_addr = 0x40;
    c->ads_addr = 0x48;
    c->ina_addr = 0x41;
    c->servo_ch = 0;
    c->ads_ch = ADS_DIFF_01;
    c->us_min = 600;
    c->us_max = 2400;
    c->pca_osc_hz = 25000000;
    c->pwm_hz = 50;
    c->shunt_mohm = 100;
    c->hang_ns = 20000000ull;
    c->cal_path = JOINT_CAL_PATH_DEFAULT;
    /* Uncalibrated guess: pot 0.5 V at 0 deg, 2.5 V at 180 deg (125 uV/count). */
    c->cal = (struct joint_cal){ 4000, 0, 20000, 180000 };
}

static bool parse_u(const char *s, unsigned long max, unsigned long *out)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(s, &end, 0);
    if (errno || end == s || *end || v > max)
        return false;
    *out = v;
    return true;
}

bool joint_hw_cfg_option(struct joint_hw_cfg *c, int opt, const char *arg)
{
    unsigned long v;
    switch (opt) {
    case 'b': c->bus = arg; return true;
    case 'k': c->cal_path = arg; return true;
    case 'P': if (!parse_u(arg, 0x77, &v) || v < 0x03) return false; c->pca_addr = (unsigned)v; return true;
    case 'A': if (!parse_u(arg, 0x77, &v) || v < 0x03) return false; c->ads_addr = (unsigned)v; return true;
    case 'I': if (!parse_u(arg, 0x77, &v) || (v && v < 0x03)) return false; c->ina_addr = (unsigned)v; return true;
    case 's': if (!parse_u(arg, 15, &v)) return false; c->servo_ch = (unsigned)v; return true;
    case 'a':
        if (strcmp(arg, "01") == 0) { c->ads_ch = ADS_DIFF_01; return true; }
        if (!parse_u(arg, 3, &v)) return false;
        c->ads_ch = (unsigned)v;
        return true;
    case 'O': if (!parse_u(arg, 50000000, &v) || v < 1000000) return false; c->pca_osc_hz = (uint32_t)v; return true;
    case 'R': if (!parse_u(arg, 100000, &v) || v == 0) return false; c->shunt_mohm = (uint32_t)v; return true;
    case 'g': if (!parse_u(arg, 10000, &v)) return false; c->hang_ns = (uint64_t)v * 1000000ull; return true;
    case 'u': {
        unsigned lo, hi;
        if (sscanf(arg, "%u,%u", &lo, &hi) != 2 || lo < 400 || hi > 2600 || lo + 500 > hi)
            return false;
        c->us_min = lo;
        c->us_max = hi;
        return true;
    }
    default:
        return false;
    }
}

int joint_cal_load(struct joint_hw_cfg *c)
{
    FILE *f = fopen(c->cal_path, "r");
    if (!f)
        return 0;
    struct joint_cal cal;
    int n = fscanf(f, "%d %d %d %d", &cal.raw_a, &cal.mdeg_a, &cal.raw_b, &cal.mdeg_b);
    fclose(f);
    if (n != 4 || !joint_cal_valid(&cal))
        return -1;
    c->cal = cal;
    return 1;
}

int joint_cal_save(const char *path, const struct joint_cal *cal)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return -1;
    fprintf(f, "%d %d %d %d\n", cal->raw_a, cal->mdeg_a, cal->raw_b, cal->mdeg_b);
    return fclose(f) == 0 ? 0 : -1;
}

int joint_hw_open(struct joint_hw *h, const struct joint_hw_cfg *cfg)
{
    memset(h, 0, sizeof(*h));
    h->cfg = *cfg;
    h->last_counts = -1;
    h->prescale = pca_prescale(cfg->pca_osc_hz, cfg->pwm_hz);
    /* 5 ms covers the longest transfer here (5 bytes at 400 kHz is ~150 us) with
     * room for scheduling; a driver that hasn't received the message by then is
     * treated as gone. */
    i2c_bus_init(&h->bus, cfg->bus, 400000, 5000000ull);
    if (cfg->hang_ns && i2c_bus_guard_start(&h->bus, cfg->hang_ns) != 0)
        return -1;
    return 0;
}

static bool wr(struct joint_hw *h, unsigned addr, const uint8_t *b, size_t n)
{
    return i2c_bus_write(&h->bus, addr, b, n) == I2C_OK;
}

static bool rd_reg(struct joint_hw *h, unsigned addr, uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_bus_xfer(&h->bus, addr, &reg, 1, out, n) == I2C_OK;
}

static bool pca_config(struct joint_hw *h)
{
    unsigned a = h->cfg.pca_addr;
    uint8_t mode1, pre;
    if (!rd_reg(h, a, PCA_MODE1, &mode1, 1) || !rd_reg(h, a, PCA_PRE_SCALE, &pre, 1))
        return false;
    if (pre != h->prescale || (mode1 & PCA_M1_SLEEP)) {
        /* PRE_SCALE can only be written while asleep. Only on first power-up or
         * a rate change, never on a plain reconnect, so the pulses don't stop. */
        const uint8_t sleep[] = { PCA_MODE1, PCA_M1_SLEEP | PCA_M1_ALLCALL };
        const uint8_t ps[] = { PCA_PRE_SCALE, h->prescale };
        const uint8_t wake[] = { PCA_MODE1, PCA_M1_AI | PCA_M1_ALLCALL };
        if (!wr(h, a, sleep, 2) || !wr(h, a, ps, 2) || !wr(h, a, wake, 2))
            return false;
        struct timespec osc = { 0, 600000 }; /* oscillator start-up: 500 us max */
        nanosleep(&osc, NULL);
        const uint8_t restart[] = { PCA_MODE1, PCA_M1_RESTART | PCA_M1_AI | PCA_M1_ALLCALL };
        if (!wr(h, a, restart, 2))
            return false;
    } else {
        const uint8_t ai[] = { PCA_MODE1, PCA_M1_AI | PCA_M1_ALLCALL };
        if (!wr(h, a, ai, 2))
            return false;
    }
    const uint8_t m2[] = { PCA_MODE2, PCA_M2_OUTDRV };
    return wr(h, a, m2, 2);
}

static bool ads_config(struct joint_hw *h)
{
    uint16_t cfg = ads1115_config(h->cfg.ads_ch);
    const uint8_t w[] = { ADS_CONFIG, (uint8_t)(cfg >> 8), (uint8_t)cfg };
    uint8_t back[2];
    if (!wr(h, h->cfg.ads_addr, w, 3) || !rd_reg(h, h->cfg.ads_addr, ADS_CONFIG, back, 2))
        return false;
    /* Bit 15 (OS) reads as status, so compare the rest: proves it is an ADS1115
     * in continuous mode, not some other chip at that address. */
    return ((((uint16_t)back[0] << 8) | back[1]) & 0x7FFF) == (cfg & 0x7FFF);
}

static bool ina_config(struct joint_hw *h)
{
    const uint8_t w[] = { INA_CONFIG, INA_CONFIG_VAL >> 8, INA_CONFIG_VAL & 0xFF };
    uint8_t back[2];
    if (!wr(h, h->cfg.ina_addr, w, 3) || !rd_reg(h, h->cfg.ina_addr, INA_CONFIG, back, 2))
        return false;
    return (((uint16_t)back[0] << 8) | back[1]) == INA_CONFIG_VAL;
}

bool joint_hw_ensure(struct joint_hw *h)
{
    if (h->ready && h->ready_reconnects == h->bus.reconnects)
        return true;
    h->ready = false;
    h->configs++;
    if (!pca_config(h) || !ads_config(h)) {
        h->config_fails++;
        return false;
    }
    h->ina_ok = h->cfg.ina_addr && ina_config(h);
    h->last_counts = -1; /* rewrite the servo position on the next command */
    h->ready_reconnects = h->bus.reconnects;
    h->ready = true;
    return true;
}

bool joint_hw_read_pos(struct joint_hw *h, int32_t *raw, int32_t *mdeg)
{
    uint8_t b[2];
    if (!rd_reg(h, h->cfg.ads_addr, ADS_CONV, b, 2)) {
        h->ads_fails++;
        h->ready = false;
        return false;
    }
    h->last_raw = be16s(b);
    *raw = h->last_raw;
    *mdeg = joint_raw_to_mdeg(&h->cfg.cal, h->last_raw);
    return true;
}

int32_t joint_hw_read_current(struct joint_hw *h)
{
    if (!h->ina_ok)
        return JOINT_CURRENT_UNKNOWN;
    uint8_t b[2];
    if (!rd_reg(h, h->cfg.ina_addr, INA_SHUNT, b, 2)) {
        h->ina_fails++;
        h->ina_ok = false; /* configured again with the others */
        h->ready = false;
        return JOINT_CURRENT_UNKNOWN;
    }
    return ina219_shunt_to_ma(be16s(b), h->cfg.shunt_mohm);
}

bool joint_hw_set_target(struct joint_hw *h, int32_t mdeg)
{
    uint32_t us = servo_us_for_mdeg(mdeg, h->cfg.us_min, h->cfg.us_max);
    uint16_t counts = pca_counts_for_us(us, h->cfg.pca_osc_hz, h->prescale);
    if ((int32_t)counts == h->last_counts)
        return true;
    /* ON at 0, OFF at `counts`, one auto-incremented write. */
    const uint8_t w[] = { (uint8_t)(PCA_LED0_ON_L + 4 * h->cfg.servo_ch), 0, 0, (uint8_t)(counts & 0xFF),
                          (uint8_t)(counts >> 8) };
    if (!wr(h, h->cfg.pca_addr, w, sizeof(w))) {
        h->pca_fails++;
        h->ready = false;
        return false;
    }
    h->pca_writes++;
    h->last_counts = counts;
    return true;
}
