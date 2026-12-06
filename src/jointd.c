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
 *   -f  fake: a simulated servo, for running the stack without the boards
 * Test option:
 *   -t N  torn-write test: after N samples, begin a write and SIGKILL itself
 *         half way, leaving the sample's sequence number odd.
 */
#include "joint_hw.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define SAMPLE_PERIOD_NS 1162791ull /* ADS1115 continuous mode at 860 SPS */
#define PULSE_SAMPLE (_PULSE_CODE_MINAVAIL + 2)

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

/* ---- fake backend: first-order servo with a slew limit ---- */
struct fake_servo {
    int64_t pos_mdeg;
    int32_t last_current_ma;
};

static void fake_step(struct fake_servo *f, int32_t target, bool powered, struct ul_sample *s)
{
    int64_t before = f->pos_mdeg;
    if (powered) {
        int64_t d = ((int64_t)target - f->pos_mdeg) / 40; /* tau ~ 46 ms */
        if (d > 700) d = 700;   /* ~600 deg/s */
        if (d < -700) d = -700;
        f->pos_mdeg += d;
    }
    int64_t moved = f->pos_mdeg - before;
    if (moved < 0)
        moved = -moved;
    f->last_current_ma = powered ? (int32_t)(80 + moved / 2) : 5;
    s->pos_mdeg = (int32_t)f->pos_mdeg;
    s->current_ma = f->last_current_ma;
}

int main(int argc, char **argv)
{
    bool fake = false;
    int prio = 30;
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

    struct ul_samples_shm *smp = ul_shm_create(UL_SHM_SAMPLES, sizeof(*smp), NULL);
    if (!smp) { perror("jointd: " UL_SHM_SAMPLES); return 1; }
    /* The loop's commands and the watchdog's state are mapped when they appear
     * (the loop starts after jointd). Until then the servo is treated as off. */
    const struct ul_commands_shm *cmd = NULL;
    const struct ul_supervisor_shm *sup = NULL;

    /* One core, never the loop's. QNX 8 accepts a runmask only if it is a single
     * CPU, all CPUs, or a cluster defined in the boot image, so "cores 0-2" needs
     * the custom image; until then jointd sits on one core. */
    if (ul_rt_pin_core(core) != 0) { perror("jointd: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("jointd: SCHED_FIFO"); return 1; }

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, PULSE_SAMPLE, 0);
    timer_t tid;
    struct itimerspec its = { { 0, (long)SAMPLE_PERIOD_NS }, { 0, (long)SAMPLE_PERIOD_NS } };
    if (chid == -1 || coid == -1 || timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0 ||
        timer_settime(tid, 0, &its, NULL) != 0) {
        perror("jointd: timer");
        return 1;
    }

    struct fake_servo f = { 60000, 0 }; /* first start: the joint rests at 60 degrees */
    struct ul_sample last;
    if (ul_sample_read(&smp->sample, &last, 4))
        f.pos_mdeg = last.pos_mdeg; /* restarted: continue from where the joint was */
    uint32_t n = 0;
    if (fake)
        printf("jointd: fake servo, %llu ns sample period, SCHED_FIFO %d\n", (unsigned long long)SAMPLE_PERIOD_NS, prio);
    else
        printf("jointd: %s PCA9685 0x%02x ch%u, ADS1115 0x%02x AIN%u, INA219 0x%02x, %llu ns period, SCHED_FIFO %d, "
               "hang guard %llu ms\n",
               hwcfg.bus, hwcfg.pca_addr, hwcfg.servo_ch, hwcfg.ads_addr, hwcfg.ads_ch, hwcfg.ina_addr,
               (unsigned long long)SAMPLE_PERIOD_NS, prio, (unsigned long long)(hwcfg.hang_ns / 1000000ull));
    fflush(stdout);

    int32_t target = (int32_t)f.pos_mdeg;
    bool have_target = fake;
    bool was_ready = false;
    uint64_t next_config_ns = 0, overruns = 0, reported_reconnects = 0;
    struct _pulse p;
    while (!g_stop) {
        if (MsgReceivePulse(chid, &p, sizeof(p), NULL) == -1)
            continue;
        /* After a stall (bus driver restart), timer pulses queue up: drop the
         * backlog instead of sampling in a burst. */
        for (;;) {
            uint64_t zero = 0;
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &zero, NULL);
            if (MsgReceivePulse(chid, &p, sizeof(p), NULL) == -1)
                break;
            overruns++;
        }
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
            fake_step(&f, target, powered, &s);
        } else {
            uint64_t now = ul_now_ns();
            if (!hw.ready && now < next_config_ns)
                continue; /* not configured: retry every 100 ms, publish nothing */
            if (!joint_hw_ensure(&hw)) {
                if (was_ready || hw.config_fails == 1) {
                    printf("jointd: chips not answering on %s (configure attempt %llu failed); retrying every 100 ms\n",
                           hwcfg.bus, (unsigned long long)hw.configs);
                    fflush(stdout);
                }
                was_ready = false;
                next_config_ns = now + 100000000ull;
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
            s.pos_mdeg = mdeg;
            s.current_ma = joint_hw_read_current(&hw);
            /* Hold the servo where it is until the loop has said something. */
            if (have_target)
                joint_hw_set_target(&hw, target);
        }
        s.t_ns = ul_now_ns();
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
               "overruns %llu, bus reconnects %llu, hang kills %llu\n",
               (unsigned long long)hw.configs, (unsigned long long)hw.config_fails, (unsigned long long)hw.ads_fails,
               (unsigned long long)hw.ina_fails, (unsigned long long)hw.pca_writes, (unsigned long long)hw.pca_fails,
               (unsigned long long)overruns, (unsigned long long)hw.bus.reconnects,
               (unsigned long long)atomic_load(&hw.bus.hang_kills));

    atomic_store(&smp->hdr.pid, 0);
    printf("jointd: stopped after %u samples\n", n);
    return 0;
}
