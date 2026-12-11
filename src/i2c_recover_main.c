/*
 * i2c_recover: free the I2C bus (see i2c_recover.h), then run the bus driver.
 *
 *   i2c_recover [-d SDA] [-c SCL] [-s] [-- driver args...]  default GPIO2 / GPIO3 (header pins 3 / 5)
 *       -s   only print the I2C controller's state (read-only), then start the driver
 *
 * Two steps, in this order:
 * 1. The controller (RP1's DesignWare I2C block, at the driver's own -p address,
 *    default 0x1f00074000). A driver killed mid-transfer can leave it enabled and
 *    busy: the next driver then cannot disable it ("dwc_i2c_enable: timeout in
 *    disabling I2C adapter") and never comes up, while SDA and SCL both read high
 *    (the controller is cut off from the pins only while they are switched away
 *    from it). As Linux's i2c-designware does before disabling (i2c_dw_disable):
 *    if it is still enabled, set ABORT, wait for the abort to finish, then disable.
 * 2. The bus: clock out a chip that holds SDA low (i2c_recover.h).
 *
 * Our slm starts bus 1's driver through this, so every restart (after a crash,
 * or after jointd's hang guard killed a frozen driver) begins on a free bus.
 * The pins are taken from the I2C block for a few microseconds only when SDA is
 * low, and handed back (function select and pad settings as they were) before
 * the driver starts. It then execs the driver: same pid, so slm and jointd's
 * hang guard see the driver itself. Never stops the driver from starting: if
 * the registers cannot be mapped, it says so and starts the driver anyway.
 * Needs root (PROCMGR_AID_MEM_PHYS on QNX), as the driver does.
 */
#include "i2c_recover.h"
#include "rp1_gpio.h"
#include "os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* DesignWare I2C registers (byte offsets). */
#define DW_IC_ENABLE        0x6cu /* bit 0 ENABLE, bit 1 ABORT */
#define DW_IC_STATUS        0x70u /* bit 0 ACTIVITY, bit 5 MST_ACTIVITY */
#define DW_IC_RAW_INTR_STAT 0x34u
#define DW_IC_TX_ABRT_SOURCE 0x80u
#define DW_IC_ENABLE_STATUS 0x9cu /* bit 0 IC_EN */
#define DW_IC_COMP_TYPE     0xfcu /* 0x44570140 on a DesignWare block */
#define DW_COMP_TYPE_VALUE  0x44570140u

static uint32_t rd(volatile uint32_t *c, unsigned off) { return c[off / 4u]; }
static void wr(volatile uint32_t *c, unsigned off, uint32_t v) { c[off / 4u] = v; }

static long long now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static void show(volatile uint32_t *c, const char *when)
{
    printf("i2c_recover: controller %s: ENABLE 0x%x STATUS 0x%x ENABLE_STATUS 0x%x RAW_INTR 0x%x TX_ABRT 0x%x\n", when,
           rd(c, DW_IC_ENABLE), rd(c, DW_IC_STATUS), rd(c, DW_IC_ENABLE_STATUS), rd(c, DW_IC_RAW_INTR_STAT),
           rd(c, DW_IC_TX_ABRT_SOURCE));
}

/* Returns a short result for the log line. */
static const char *controller_off(volatile uint32_t *c)
{
    if (rd(c, DW_IC_COMP_TYPE) != DW_COMP_TYPE_VALUE)
        return "not a DesignWare block at that address; left alone";
    if (!(rd(c, DW_IC_ENABLE_STATUS) & 1u) && !(rd(c, DW_IC_ENABLE) & 1u))
        return "already disabled";
    show(c, "before");
    uint32_t en = rd(c, DW_IC_ENABLE);
    if (!(en & 1u)) { /* ABORT only works while enabled */
        wr(c, DW_IC_ENABLE, 1u);
        en = 1u;
    }
    wr(c, DW_IC_ENABLE, en | 2u);
    long long t0 = now_us();
    while ((rd(c, DW_IC_ENABLE) & 2u) && now_us() - t0 < 10000)
        ;
    bool aborted = !(rd(c, DW_IC_ENABLE) & 2u);
    wr(c, DW_IC_ENABLE, 0u);
    t0 = now_us();
    while ((rd(c, DW_IC_ENABLE_STATUS) & 1u) && now_us() - t0 < 10000)
        ;
    show(c, "after");
    if (rd(c, DW_IC_ENABLE_STATUS) & 1u)
        return aborted ? "aborted, but still enabled after 10 ms" : "abort and disable both timed out";
    return aborted ? "was enabled: aborted and disabled" : "was enabled: abort timed out, then disabled";
}

static unsigned long long driver_base(int argc, char **argv, int from)
{
    for (int k = from; k < argc; k++)
        if (!strncmp(argv[k], "-p", 2) && argv[k][2])
            return strtoull(argv[k] + 2, NULL, 0);
    return 0x1f00074000ull;
}

struct pins {
    struct rp1_gpio g;
    unsigned sda, scl;
    uint32_t ctrl[2], pad[2];
};

static void oe(struct pins *p, unsigned pin, bool drive_low)
{
    p->g.rio[((drive_low ? RP1_ALIAS_SET : RP1_ALIAS_CLR) + RP1_RIO_OE) / 4u] = 1u << pin;
}

static void set_scl(void *c, bool rel) { struct pins *p = c; oe(p, p->scl, !rel); }
static void set_sda(void *c, bool rel) { struct pins *p = c; oe(p, p->sda, !rel); }
static bool get_scl(void *c) { struct pins *p = c; return rp1_gpio_get(&p->g, p->scl); }
static bool get_sda(void *c) { struct pins *p = c; return rp1_gpio_get(&p->g, p->sda); }

static void delay_us(void *c, unsigned us)
{
    (void)c;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    do
        clock_gettime(CLOCK_MONOTONIC, &t);
    while ((t.tv_sec - t0.tv_sec) * 1000000000L + (t.tv_nsec - t0.tv_nsec) < (long)us * 1000L);
}

/* Released (OE off, OUT 0 so "drive" means low), input enabled, on SYS_RIO. */
static void take(struct pins *p, int i, unsigned pin)
{
    p->ctrl[i] = p->g.bank[(8u * pin + 4u) / 4u];
    p->pad[i] = p->g.pads[(4u + 4u * pin) / 4u];
    oe(p, pin, false);
    rp1_gpio_clr(&p->g, pin);
    p->g.pads[(4u + 4u * pin) / 4u] = (p->pad[i] & ~(1u << 7)) | (1u << 6); /* OD = 0, IE = 1 */
    p->g.bank[(8u * pin + 4u) / 4u] = (p->ctrl[i] & ~0x1fu) | RP1_FUNCSEL_SYS_RIO;
}

static void give_back(struct pins *p, int i, unsigned pin)
{
    oe(p, pin, false);
    p->g.bank[(8u * pin + 4u) / 4u] = p->ctrl[i];
    p->g.pads[(4u + 4u * pin) / 4u] = p->pad[i];
}

static bool parse_pin(const char *s, unsigned *out)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || *end || v < 0 || v > 27)
        return false;
    *out = (unsigned)v;
    return true;
}

int main(int argc, char **argv)
{
    struct pins p;
    memset(&p, 0, sizeof(p));
    p.sda = 2;
    p.scl = 3;
    bool status_only = false;
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "-s")) {
            status_only = true;
            continue;
        }
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (i + 1 < argc && !strcmp(argv[i], "-d") && parse_pin(argv[i + 1], &p.sda)) {
            i++;
            continue;
        }
        if (i + 1 < argc && !strcmp(argv[i], "-c") && parse_pin(argv[i + 1], &p.scl)) {
            i++;
            continue;
        }
        fprintf(stderr, "usage: %s [-d SDA] [-c SCL] [-s] [-- driver args...]   (GPIO numbers 0-27; default 2, 3)\n", argv[0]);
        return 2;
    }

    int rc = 0;
    unsigned long long base = driver_base(argc, argv, i);
    volatile uint32_t *ctl = os_map_rp1(base, 0x1000u);
    if (!ctl)
        printf("i2c_recover: controller at 0x%llx: cannot map (needs root); not checked\n", base);
    else if (status_only) {
        show(ctl, "now");
        printf("i2c_recover: COMP_TYPE 0x%x\n", rd(ctl, DW_IC_COMP_TYPE));
    } else
        printf("i2c_recover: controller at 0x%llx: %s\n", base, controller_off(ctl));
    if (status_only) {
    } else if (!rp1_gpio_open(&p.g, false)) {
        printf("i2c_recover: GPIO%u/GPIO%u: cannot map the RP1 registers (needs root); not checked\n", p.sda, p.scl);
        rc = 1;
    } else {
        take(&p, 0, p.sda);
        take(&p, 1, p.scl);
        struct i2c_recover_io io = { &p, set_scl, set_sda, get_scl, get_sda, delay_us };
        unsigned clocks;
        enum i2c_recover_result r = i2c_recover_bus(&io, &clocks);
        give_back(&p, 1, p.scl);
        give_back(&p, 0, p.sda);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        printf("i2c_recover: %ld.%03ld s GPIO%u/GPIO%u: %s (%u clocks)\n", (long)now.tv_sec,
               now.tv_nsec / 1000000L, p.sda, p.scl, i2c_recover_name(r), clocks);
        rc = r == I2C_RECOVER_IDLE || r == I2C_RECOVER_FREED ? 0 : 1;
    }
    fflush(stdout);
    if (i < argc) {
        execv(argv[i], &argv[i]);
        perror("i2c_recover: exec");
        return 127;
    }
    return rc;
}
