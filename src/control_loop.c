/*
 * control_loop: the 500 Hz loop that must never miss a deadline.
 *
 * Alone on one core at SCHED_FIFO, memory locked. It wakes only on its own
 * timer tick, reads the newest sample (mapped read-only from jointd), decides,
 * writes the command to its own object and sends a heartbeat event to the
 * watchdog. The OS-specific parts (tick, heartbeat) are in os.h; this file is
 * the same on QNX and Linux. It never waits on jointd, the I2C driver or the AI: if their data
 * stops, the input goes stale and the cycle is counted as degraded, still on time.
 *
 * Start order: watchdog, loopd, jointd, then control_loop (it maps their
 * objects at start and waits up to 5 s for them).
 *
 * Rules for the code between LOOP-BEGIN and LOOP-END (checked by
 * tests/check_loop_rules.sh): no allocation, no stdio, no sleeping, no blocking
 * message sends, no mutexes. os_link_send never blocks (a QNX pulse, or a
 * Linux datagram with MSG_DONTWAIT).
 */
#include "loop_logic.h"
#include "os.h"
#include "rp1_gpio.h"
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

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-c core] [-p prio] [-s] [-n]\n"
            "  -c core  CPU to run on alone (default 3)\n"
            "  -p prio  SCHED_FIFO priority (default 80, UL_PRIO_LOOP)\n"
            "  -s       simulate GPIO (no RP1, e.g. under QEMU)\n"
            "  -n       no watchdog heartbeat (testing only)\n",
            argv0);
}

static void stat_max(_Atomic uint64_t *m, uint64_t v)
{
    if (v > atomic_load_explicit(m, memory_order_relaxed))
        atomic_store_explicit(m, v, memory_order_relaxed);
}

int main(int argc, char **argv)
{
    unsigned core = 3;
    int prio = UL_PRIO_LOOP;
    bool sim_gpio = false, no_hb = false;
    int opt;
    while ((opt = getopt(argc, argv, "c:p:snh")) != -1) {
        switch (opt) {
        case 'c': core = (unsigned)atoi(optarg); break;
        case 'p': prio = atoi(optarg); break;
        case 's': sim_gpio = true; break;
        case 'n': no_hb = true; break;
        default: usage(argv[0]); return opt == 'h' ? 0 : 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct ul_commands_shm *cmd = ul_shm_create(UL_SHM_COMMANDS, sizeof(*cmd), NULL);
    if (!cmd) { perror("control_loop: " UL_SHM_COMMANDS); return 1; }
    const struct ul_samples_shm *smp = ul_shm_attach(UL_SHM_SAMPLES, sizeof(*smp), 5000);
    if (!smp) { perror("control_loop: " UL_SHM_SAMPLES " (start jointd first)"); return 1; }
    const struct ul_supervisor_shm *sup = ul_shm_attach(UL_SHM_SUPERVISOR, sizeof(*sup), 5000);
    if (!sup) { perror("control_loop: " UL_SHM_SUPERVISOR " (start watchdog first)"); return 1; }
    const struct ul_setpoint_shm *spt = ul_shm_attach(UL_SHM_SETPOINT, sizeof(*spt), 5000);
    if (!spt) { perror("control_loop: " UL_SHM_SETPOINT " (start loopd first)"); return 1; }

    struct rp1_gpio gpio;
    if (!rp1_gpio_open(&gpio, sim_gpio) || !rp1_gpio_output(&gpio, UL_GPIO_TIMING, false)) {
        perror("control_loop: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }

    struct os_link wd = { UL_WATCHDOG_NAME, -1 };
    if (!no_hb && os_link_open(&wd, UL_WATCHDOG_NAME) != 0) {
        perror("control_loop: watchdog not running (start it first)");
        return 1;
    }

    if (ul_rt_pin_core(core) != 0) { perror("control_loop: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("control_loop: SCHED_FIFO"); return 1; }
    if (ul_rt_lock_memory(32768) != 0) { perror("control_loop: mlockall"); return 1; }

    /* First tick on a period boundary a little in the future, then every 2 ms. */
    uint64_t t0 = ul_now_ns();
    uint64_t start = (t0 / UL_PERIOD_NS + 10) * UL_PERIOD_NS;
    struct os_tick tick;
    if (os_tick_start(&tick, start, UL_PERIOD_NS, prio) != 0) { perror("control_loop: tick"); return 1; }

    struct ul_ctl ctl;
    struct ul_sample s0 = { 0 };
    ul_ctl_init(&ctl, ul_sample_read(&smp->sample, &s0, 8) ? s0.pos_mdeg : atomic_load(&spt->setpoint_mdeg));
    memset(&cmd->stats, 0, sizeof(cmd->stats));
    atomic_store(&cmd->stats.started_ns, start);
    atomic_store(&cmd->safe_request, 0u);
    atomic_store(&cmd->safe_reason, (uint32_t)UL_SAFE_NONE);

    printf("control_loop: %s, core %u, SCHED_FIFO %d, period %llu ns, gpio %s, heartbeat %s\n",
           OS_NAME, core, prio, (unsigned long long)UL_PERIOD_NS, gpio.simulated ? "simulated" : "RP1",
           no_hb ? "off" : "on");
    fflush(stdout);

    uint64_t last_k = 0;
    uint32_t cmd_n = 0;

    /* LOOP-BEGIN */
    while (!g_stop) {
        if (os_tick_wait(&tick) != 0)
            continue; /* EINTR on shutdown */

        uint64_t now = ul_now_ns();
        if (now < start)
            continue;
        uint64_t k = (now - start) / UL_PERIOD_NS + 1; /* tick index we are serving */
        if (k <= last_k)
            continue; /* a late wake-up for a tick already served */
        if (last_k != 0 && k > last_k + 1)
            atomic_fetch_add_explicit(&cmd->stats.misses, k - last_k - 1, memory_order_relaxed);
        last_k = k;

        rp1_gpio_set(&gpio, UL_GPIO_TIMING);

        uint64_t tick = start + (k - 1) * UL_PERIOD_NS;
        uint64_t wake = now - tick;
        stat_max(&cmd->stats.wake_max_ns, wake);
        uint64_t us = wake / 1000u;
        atomic_fetch_add_explicit(&cmd->stats.hist_wake_us[us < UL_HIST_US ? us : UL_HIST_US], 1u,
                                  memory_order_relaxed);

        struct ul_sample s = { 0 };
        struct ul_step_in in;
        in.have_sample = ul_sample_read_within(&smp->sample, &s, UL_SAMPLE_WAIT_NS);
        in.pos_mdeg = s.pos_mdeg;
        in.sample_t_ns = in.have_sample ? s.t_ns : 0;
        /* Age is judged against the clock read after the sample: jointd wakes on
           the same tick and may stamp its sample just after our wake-up. */
        in.now_ns = ul_now_ns();
        in.setpoint_mdeg = atomic_load_explicit(&spt->setpoint_mdeg, memory_order_relaxed);
        in.outputs_on = atomic_load_explicit(&sup->oe_safe, memory_order_acquire) == 0;
        in.angle_implausible = atomic_load_explicit(&smp->angle_implausible, memory_order_acquire) != 0;

        struct ul_step_out out;
        ul_ctl_step(&ctl, &in, &out);

        if (out.stale)
            atomic_fetch_add_explicit(&cmd->stats.degraded, 1u, memory_order_relaxed);
        /* the reason first: the watchdog reads it after seeing the request */
        atomic_store_explicit(&cmd->safe_reason, ctl.safe_reason, memory_order_release);
        if (out.enter_safe) {
            atomic_store_explicit(&cmd->safe_request, 1u, memory_order_release);
            atomic_fetch_add_explicit(&cmd->stats.safe_requests, 1u, memory_order_relaxed);
        }
        if (out.leave_safe)
            atomic_store_explicit(&cmd->safe_request, 0u, memory_order_release);
        if (out.write_command) {
            struct ul_command c = { out.target_mdeg, now, ++cmd_n };
            ul_command_write(&cmd->command, &c);
        }
        atomic_store_explicit(&cmd->ref_mdeg, out.ref_mdeg, memory_order_relaxed);

        if (!no_hb && os_link_send(&wd, UL_PULSE_HEARTBEAT, (int)(k & 0x7fffffff)) != 0)
            atomic_fetch_add_explicit(&cmd->stats.hb_fail, 1u, memory_order_relaxed);

        atomic_fetch_add_explicit(&cmd->stats.cycles, 1u, memory_order_relaxed);

        uint64_t end = ul_now_ns();
        stat_max(&cmd->stats.work_max_ns, end - now);
        if (end >= tick + UL_PERIOD_NS)
            atomic_fetch_add_explicit(&cmd->stats.misses, 1u, memory_order_relaxed);

        rp1_gpio_clr(&gpio, UL_GPIO_TIMING);
    }
    /* LOOP-END */

    os_tick_stop(&tick);
    atomic_store(&cmd->hdr.pid, 0);
    printf("control_loop: stopped after %llu cycles, %llu missed\n",
           (unsigned long long)atomic_load(&cmd->stats.cycles),
           (unsigned long long)atomic_load(&cmd->stats.misses));
    return 0;
}
