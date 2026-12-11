/*
 * jointcal: two-point calibration of the servo's feedback pot.
 *
 *   jointcal [-1 deg] [-2 deg] [I2C options]        (as root, with the stack stopped)
 *
 * Drives the servo to two angles (default 30 and 150 degrees, clear of the end
 * stops), averages the ADS1115 reading at each, and writes
 * "raw_a mdeg_a raw_b mdeg_b" to the calibration file jointd reads.
 *
 * It needs the outputs on, so it drives the PCA9685 OE pin itself. It refuses
 * to run while the watchdog is alive (the watchdog owns that pin), and it
 * always sets OE high (outputs off) on exit, Ctrl-C or kill.
 */
#include "joint_hw.h"
#include "rp1_gpio.h"
#include "ul_shm.h"

#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct rp1_gpio g_gpio;
static volatile sig_atomic_t g_gpio_ok;

static void outputs_off(void)
{
    if (g_gpio_ok)
        rp1_gpio_set(&g_gpio, UL_GPIO_OE); /* OE high = outputs disabled */
}

static void on_signal(int sig)
{
    outputs_off();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void sleep_ms(unsigned ms)
{
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

/* Average `n` readings, one per ADS1115 conversion. Returns false on bus errors. */
static bool average(struct joint_hw *h, unsigned n, int32_t *mean, int32_t *spread, int32_t *ma)
{
    int64_t sum = 0;
    int32_t lo = INT32_MAX, hi = INT32_MIN;
    for (unsigned i = 0; i < n; i++) {
        int32_t raw, mdeg;
        if (!joint_hw_read_pos(h, &raw, &mdeg))
            return false;
        sum += raw;
        if (raw < lo) lo = raw;
        if (raw > hi) hi = raw;
        struct timespec t = { 0, 1200000 }; /* > one conversion at 860 SPS */
        nanosleep(&t, NULL);
    }
    *mean = (int32_t)(sum / n);
    *spread = hi - lo;
    *ma = joint_hw_read_current(h);
    return true;
}

int main(int argc, char **argv)
{
    struct joint_hw_cfg cfg;
    joint_hw_cfg_default(&cfg);
    int32_t deg_a = 30, deg_b = 150;
    int opt;
    while ((opt = getopt(argc, argv, "1:2:h" JOINT_HW_OPTS)) != -1) {
        switch (opt) {
        case '1': deg_a = atoi(optarg); break;
        case '2': deg_b = atoi(optarg); break;
        default:
            if (opt != 'h' && opt != '?' && joint_hw_cfg_option(&cfg, opt, optarg))
                break;
            fprintf(stderr, "usage: %s [-1 deg] [-2 deg] [I2C options]   (default 30 and 150)\n" JOINT_HW_USAGE,
                    argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    if (deg_a < 5 || deg_b > 175 || deg_b - deg_a < 30) {
        fprintf(stderr, "jointcal: pick two angles in 5..175, at least 30 degrees apart\n");
        return 2;
    }

    /* The watchdog owns OE. Never fight it. */
    const struct ul_supervisor_shm *sup = ul_shm_attach(UL_SHM_SUPERVISOR, sizeof(*sup), 0);
    if (sup) {
        pid_t pid = atomic_load(&sup->hdr.pid);
        if (pid > 0 && kill(pid, 0) == 0) {
            fprintf(stderr, "jointcal: the watchdog (pid %d) is running; stop the stack first\n", (int)pid);
            return 1;
        }
    }

    if (!rp1_gpio_open(&g_gpio, false) || !rp1_gpio_output(&g_gpio, UL_GPIO_OE, true)) {
        perror("jointcal: RP1 GPIO (run as root)");
        return 1;
    }
    g_gpio_ok = 1;
    atexit(outputs_off);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);

    cfg.hang_ns = 0; /* no hang guard here: a stuck transfer just fails the run */
    struct joint_hw h;
    if (joint_hw_open(&h, &cfg) != 0 || !joint_hw_ensure(&h)) {
        fprintf(stderr, "jointcal: PCA9685 0x%02x / ADS1115 0x%02x not answering on %s (try i2c_traffic -S)\n",
                cfg.pca_addr, cfg.ads_addr, cfg.bus);
        return 1;
    }
    printf("jointcal: chips ok on %s (INA219 %s). Outputs ON for about 5 s.\n", cfg.bus, h.ina_ok ? "ok" : "absent");
    fflush(stdout);

    int32_t raw[2], spread[2], ma[2];
    int32_t deg[2] = { deg_a, deg_b };
    joint_hw_set_target(&h, deg[0] * 1000);
    rp1_gpio_clr(&g_gpio, UL_GPIO_OE); /* outputs on */
    for (int i = 0; i < 2; i++) {
        joint_hw_set_target(&h, deg[i] * 1000);
        sleep_ms(1500); /* let it arrive and settle */
        if (!average(&h, 400, &raw[i], &spread[i], &ma[i])) {
            outputs_off();
            fprintf(stderr, "jointcal: bus error while reading at %d deg\n", deg[i]);
            return 1;
        }
        char cur[24];
        if (ma[i] == JOINT_CURRENT_UNKNOWN)
            snprintf(cur, sizeof(cur), "unknown");
        else
            snprintf(cur, sizeof(cur), "%d mA", ma[i]);
        printf("  %3d deg: raw %6d (spread %d counts = %.2f mV), current %s\n", deg[i], raw[i], spread[i],
               spread[i] * 0.125, cur);
        fflush(stdout);
    }
    outputs_off();

    struct joint_cal cal = { raw[0], deg[0] * 1000, raw[1], deg[1] * 1000 };
    if (!joint_cal_valid(&cal)) {
        fprintf(stderr, "jointcal: readings too close (%d vs %d): is the pot wire on %s?\n", raw[0], raw[1],
                ads1115_input_name(cfg.ads_ch));
        return 1;
    }
    if (joint_cal_save(cfg.cal_path, &cal) != 0) {
        perror("jointcal: write calibration");
        return 1;
    }
    double per_deg = (double)(raw[1] - raw[0]) / (deg[1] - deg[0]);
    printf("jointcal: %.1f counts/deg (%.2f mdeg/count); extrapolated 0 deg = raw %.0f, 180 deg = raw %.0f; saved to %s\n",
           per_deg, 1000.0 / per_deg, raw[0] - deg[0] * per_deg, raw[0] + (180 - deg[0]) * per_deg, cfg.cal_path);
    return 0;
}
