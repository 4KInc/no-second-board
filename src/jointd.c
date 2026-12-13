/*
 * jointd: the only process that talks to the I2C bus.
 *
 * Every sample period it reads the joint angle and servo current, publishes
 * them to shared memory with a timestamp, and applies the newest command from
 * the control loop to the servo. If jointd (or the I2C driver under it) dies,
 * samples stop, the loop sees stale input and the watchdog de-energizes the
 * servo. jointd can be restarted at any time and re-initializes every chip.
 *
 * It is the only writer of /sp2k_samples. It reads the loop's commands and the
 * watchdog's OE state through read-only mappings.
 *
 * Backends:
 *   (default) i2c: PCA9685 + ADS1115 + INA219 on /dev/i2c1 (see joint_hw.h).
 *             Survives the bus driver: transfers have deadlines, a hung driver
 *             is killed by the hang guard, and after any reconnect every chip
 *             is configured again before the next sample is published.
 *             While the chips can't be read, no sample is published: the loop
 *             sees stale input and the watchdog makes the joint safe.
 *   -f  fake: a simulated servo (fake_servo.h), for running the stack without
 *       the boards; SIGUSR1 applies the fault in FAKE_FAULT_PATH, SIGUSR2 clears it
 * Every reading is checked before it is published (angle_check.h): an
 * implausible one is not published, and ANGLE_TRIP_AFTER in a row raise
 * angle_implausible in /sp2k_samples, so the loop asks for the safe state.
 *
 * Test option:
 *   -t N  torn-write test: after N samples, begin a write and SIGKILL itself
 *         half way, leaving the sample's sequence number odd.
 * Test build only (jointd_test, built with -DUL_TEST_HOOKS; jointd has none of it):
 *   real backend: SIGUSR1 makes every reading come out as if the wiper were
 *   shorted to ground (ADS1115 count 0), SIGUSR2 ends it. Used by the fault
 *   campaign's "jointd sensor_implausible" fault.
 */
#include "angle_check.h"
#include "fake_servo.h"
#include "joint_hw.h"
#include "os.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SAMPLE_PERIOD_NS UL_SAMPLE_PERIOD_NS /* ADS1115 continuous mode at 860 SPS */

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

/* ---- fake backend: fake_servo.c. SIGUSR1: apply the fault spec in
 * FAKE_FAULT_PATH (written by fault_injector), SIGUSR2: clear it. ---- */
static volatile sig_atomic_t g_fault_set, g_fault_clear;
static void on_usr1(int sig) { (void)sig; g_fault_set = 1; }
static void on_usr2(int sig) { (void)sig; g_fault_clear = 1; }

#ifdef UL_TEST_HOOKS
static volatile sig_atomic_t g_hook_bad_angle;
static void on_hook_on(int sig) { (void)sig; g_hook_bad_angle = 1; }
static void on_hook_off(int sig) { (void)sig; g_hook_bad_angle = 0; }
#endif

static void fake_poll_fault(struct fake_servo *f)
{
    if (g_fault_clear) {
        g_fault_clear = 0;
        fake_servo_fault(f, "none");
        printf("jointd: fake fault cleared\n");
        fflush(stdout);
    }
    if (g_fault_set) {
        g_fault_set = 0;
        char spec[64] = "";
        FILE *fp = fopen(FAKE_FAULT_PATH, "r");
        if (fp) {
            if (!fgets(spec, sizeof(spec), fp))
                spec[0] = '\0';
            fclose(fp);
        }
        spec[strcspn(spec, "\n")] = '\0';
        int rc = fake_servo_fault(f, spec);
        printf("jointd: fake fault \"%s\" %s (joint at %.1f deg)\n", spec, rc == 0 ? "applied" : "not understood",
               f->pos_mdeg / 1000.0);
        fflush(stdout);
    }
}

int main(int argc, char **argv)
{
    bool fake = false;
    int prio = UL_PRIO_JOINTD;
    unsigned core = 1;
    unsigned torn_after = 0;
    int opt;
    struct joint_hw_cfg hwcfg;
    joint_hw_cfg_default(&hwcfg);
    while ((opt = getopt(argc, argv, "fp:c:t:h" JOINT_HW_OPTS)) != -1) {
        switch (opt) {
        case 'f': fake = true; break;
        case 'p': prio = atoi(optarg); break;
        case 'c': core = (unsigned)atoi(optarg); break;
        case 't': torn_after = (unsigned)atoi(optarg); break;
        default:
            if (opt != 'h' && opt != '?' && joint_hw_cfg_option(&hwcfg, opt, optarg))
                break;
            if (opt != 'h' && opt != '?')
                fprintf(stderr, "jointd: bad value for -%c: %s\n", opt, optarg);
            fprintf(stderr, "usage: %s [-f] [-p prio] [-c core] [-t N] [I2C options]\n"
                            "  -f    fake servo (no I2C)\n"
                            "  -c    CPU to run on (default 1; never the loop's core 3)\n"
                            "  -t N  torn-write test: die half way through sample N+1\n"
                            JOINT_HW_USAGE, argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    struct joint_hw hw;
    if (!fake) {
        int cal = joint_cal_load(&hwcfg);
        if (cal < 0) {
            fprintf(stderr, "jointd: %s is invalid; run jointcal again\n", hwcfg.cal_path);
            return 1;
        }
        if (cal == 0)
            fprintf(stderr, "jointd: WARNING no calibration at %s, guessing 0.5-2.5 V = 0-180 deg; run jointcal\n",
                    hwcfg.cal_path);
        if (joint_hw_open(&hw, &hwcfg) != 0) {
            perror("jointd: hang guard");
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    if (fake) {
        sa.sa_handler = on_usr1;
        sigaction(SIGUSR1, &sa, NULL);
        sa.sa_handler = on_usr2;
        sigaction(SIGUSR2, &sa, NULL);
    } else {
#ifdef UL_TEST_HOOKS
        sa.sa_handler = on_hook_on;
        sigaction(SIGUSR1, &sa, NULL);
        sa.sa_handler = on_hook_off;
        sigaction(SIGUSR2, &sa, NULL);
#else
        /* Real joint: a fake-servo fault (fault_injector fake) means nothing here.
         * Ignored, so a stray one cannot kill jointd (SIGUSR1/2 terminate by default). */
        sa.sa_handler = SIG_IGN;
        sigaction(SIGUSR1, &sa, NULL);
        sigaction(SIGUSR2, &sa, NULL);
#endif
    }

    struct ul_samples_shm *smp = ul_shm_create(UL_SHM_SAMPLES, sizeof(*smp), NULL);
    if (!smp) { perror("jointd: " UL_SHM_SAMPLES); return 1; }
    atomic_store(&smp->angle_implausible, 0u); /* a restarted jointd judges afresh */
    /* The loop's commands and the watchdog's state are mapped when they appear
     * (the loop starts after jointd). Until then the servo is treated as off. */
    const struct ul_commands_shm *cmd = NULL;
    const struct ul_supervisor_shm *sup = NULL;

    /* One core, never the loop's. QNX 8 accepts a runmask only if it is a single
     * CPU, all CPUs, or a cluster defined in the boot image, so "cores 0-2" needs
     * the custom image; until then jointd sits on one core. */
    if (ul_rt_pin_core(core) != 0) { perror("jointd: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("jointd: SCHED_FIFO"); return 1; }

    struct os_tick tick;
    if (os_tick_start(&tick, 0, SAMPLE_PERIOD_NS, prio) != 0) {
        perror("jointd: tick");
        return 1;
    }

    struct fake_servo f;
    fake_servo_init(&f, 60000, SAMPLE_PERIOD_NS); /* first start: the joint rests at 60 degrees */
    struct ul_sample last;
    if (ul_sample_read(&smp->sample, &last, 4))
        f.pos_mdeg = last.pos_mdeg; /* restarted: continue from where the joint was */
    uint32_t n = 0;
    if (fake)
        printf("jointd: %s, fake servo, %llu ns sample period, SCHED_FIFO %d\n", OS_NAME,
               (unsigned long long)SAMPLE_PERIOD_NS, prio);
    else
        printf("jointd: %s PCA9685 0x%02x ch%u, ADS1115 0x%02x %s, INA219 0x%02x, %llu ns period, SCHED_FIFO %d, "
               "hang guard %llu ms\n",
               hwcfg.bus, hwcfg.pca_addr, hwcfg.servo_ch, hwcfg.ads_addr, ads1115_input_name(hwcfg.ads_ch), hwcfg.ina_addr,
               (unsigned long long)SAMPLE_PERIOD_NS, prio, (unsigned long long)(hwcfg.hang_ns / 1000000ull));
#ifdef UL_TEST_HOOKS
    if (!fake)
        printf("jointd: TEST BUILD: SIGUSR1 makes the angle read as if the wiper were shorted to ground, SIGUSR2 ends it\n");
#endif
    printf("jointd: angle check: travel %d..%d deg +-%d, jumps over %d deg + %d deg/s, %u in a row trip (%.1f ms)\n",
           UL_SERVO_MIN_MDEG / 1000, UL_SERVO_MAX_MDEG / 1000, ANGLE_RANGE_MARGIN_MDEG / 1000,
           ANGLE_JUMP_FLOOR_MDEG / 1000, ANGLE_MAX_RATE_MDEG_S / 1000, ANGLE_TRIP_AFTER,
           ANGLE_TRIP_AFTER * SAMPLE_PERIOD_NS / 1e6);
    fflush(stdout);

    struct angle_check ac;
    angle_check_init(&ac);
    bool angle_flag = false;
    enum angle_verdict last_bad = ANGLE_OK;
    int32_t last_bad_mdeg = 0;
    int32_t target = (int32_t)f.pos_mdeg;
    bool have_target = fake;
    bool was_ready = false;
    uint64_t next_config_ns = 0, overruns = 0, reported_reconnects = 0;
    while (!g_stop) {
        if (os_tick_wait(&tick) != 0)
            continue;
        /* After a stall (bus driver restart), ticks are already due: drop the
         * backlog instead of sampling in a burst. */
        overruns += os_tick_drain(&tick);
        if (!cmd && (n % 100) == 0)
            cmd = ul_shm_attach(UL_SHM_COMMANDS, sizeof(*cmd), 0);
        if (!sup && (n % 100) == 0)
            sup = ul_shm_attach(UL_SHM_SUPERVISOR, sizeof(*sup), 0);
        struct ul_command c;
        if (cmd && ul_command_read(&cmd->command, &c, 4)) {
            target = c.target_mdeg;
            have_target = true;
        }
        bool powered = sup && atomic_load_explicit(&sup->oe_safe, memory_order_acquire) == 0;

        struct ul_sample s;
        if (fake) {
            fake_poll_fault(&f);
            fake_servo_step(&f, target, powered, &s);
        } else {
            uint64_t now = ul_now_ns();
            if (!hw.ready && now < next_config_ns)
                continue; /* not configured: wait for the next attempt, publish nothing */
            if (!joint_hw_ensure(&hw)) {
                /* Bus driver gone (crashed, being restarted): try again on the next
                 * tick, so the joint is back as soon as the driver is (opening a
                 * missing device costs microseconds). Driver up but the chips not
                 * answering: every 100 ms. */
                bool bus_down = hw.bus.down_since_ns != 0;
                if (was_ready || hw.config_fails == 1) {
                    printf("jointd: %s on %s (configure attempt %llu failed); retrying %s\n",
                           bus_down ? "bus driver gone" : "chips not answering", hwcfg.bus,
                           (unsigned long long)hw.configs, bus_down ? "every sample" : "every 100 ms");
                    fflush(stdout);
                }
                was_ready = false;
                next_config_ns = bus_down ? 0 : now + 100000000ull;
                continue;
            }
            if (!was_ready) {
                printf("jointd: chips configured (attempt %llu, bus reconnects %llu, last outage %.1f ms, INA219 %s)\n",
                       (unsigned long long)hw.configs, (unsigned long long)hw.bus.reconnects,
                       hw.bus.last_outage_ns / 1e6, hw.ina_ok ? "ok" : "absent");
                fflush(stdout);
                was_ready = true;
            }
            if (hw.bus.reconnects != reported_reconnects) {
                reported_reconnects = hw.bus.reconnects;
                /* i2c_bus counts only real reconnects (after an outage), not the first connect. */
                printf("jointd: bus driver came back after %.1f ms (hang kills %llu)\n", hw.bus.last_outage_ns / 1e6,
                       (unsigned long long)atomic_load(&hw.bus.hang_kills));
                fflush(stdout);
            }
            int32_t raw, mdeg;
            if (!joint_hw_read_pos(&hw, &raw, &mdeg))
                continue; /* no fresh sample: the loop will see it as stale */
#ifdef UL_TEST_HOOKS
            if (g_hook_bad_angle) {
                raw = 0; /* as if the wiper were shorted to ground */
                mdeg = joint_raw_to_mdeg(&hw.cfg.cal, raw);
            }
#endif
            s.pos_mdeg = mdeg;
            s.current_ma = joint_hw_read_current(&hw);
            /* Hold the servo where it is until the loop has said something. */
            if (have_target)
                joint_hw_set_target(&hw, target);
        }
        s.t_ns = ul_now_ns();

        enum angle_verdict av = angle_check_step(&ac, s.pos_mdeg, s.t_ns);
        if (av != ANGLE_OK) {
            atomic_fetch_add_explicit(&smp->implausible_samples, 1u, memory_order_relaxed);
            last_bad = av;
            last_bad_mdeg = s.pos_mdeg;
        }
        if (ac.tripped && !angle_flag) {
            atomic_store(&smp->implausible_trip_ns, s.t_ns);
            atomic_fetch_add(&smp->implausible_trips, 1u);
            atomic_store_explicit(&smp->angle_implausible, 1u, memory_order_release);
            angle_flag = true;
            printf("jointd: angle_implausible: %u readings in a row rejected (last %.1f deg, %s); loop asked for safe\n",
                   ac.bad_run, last_bad_mdeg / 1000.0, angle_verdict_name(last_bad));
            fflush(stdout);
        } else if (!ac.tripped && angle_flag) {
            atomic_store_explicit(&smp->angle_implausible, 0u, memory_order_release);
            angle_flag = false;
            printf("jointd: angle plausible again (%.1f deg); %llu readings rejected so far\n", s.pos_mdeg / 1000.0,
                   (unsigned long long)ac.implausible);
            fflush(stdout);
        }
        if (av != ANGLE_OK)
            continue; /* not published: the loop holds, as for a missing sample */

        s.n = ++n;
        if (torn_after && n > torn_after) {
            printf("jointd: torn-write test: dying half way through sample %u\n", n);
            fflush(stdout);
            ul_sample_write_begin_only(&smp->sample, &s);
            raise(SIGKILL);
        }
        ul_sample_write(&smp->sample, &s);
    }
    if (!fake)
        printf("jointd: configs %llu (failed %llu), ADS fails %llu, INA fails %llu, PCA writes %llu (failed %llu), "
               "overruns %llu, bus reconnects %llu, hang kills %llu, implausible angles %llu (trips %llu)\n",
               (unsigned long long)hw.configs, (unsigned long long)hw.config_fails, (unsigned long long)hw.ads_fails,
               (unsigned long long)hw.ina_fails, (unsigned long long)hw.pca_writes, (unsigned long long)hw.pca_fails,
               (unsigned long long)overruns, (unsigned long long)hw.bus.reconnects,
               (unsigned long long)atomic_load(&hw.bus.hang_kills), (unsigned long long)ac.implausible,
               (unsigned long long)ac.trips);

    atomic_store(&smp->hdr.pid, 0);
    printf("jointd: stopped after %u samples\n", n);
    return 0;
}
