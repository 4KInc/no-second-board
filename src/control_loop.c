/*
 * control_loop: the 500 Hz loop that must never miss a deadline.
 *
 * Alone on one core at SCHED_FIFO, memory locked. It wakes only on its own
 * timer pulse, reads the newest sample from shared memory, decides, writes the
 * command to shared memory and sends a heartbeat pulse to the watchdog. It never
 * waits on jointd, the I2C driver or the AI: if their data stops, the input goes
 * stale and the cycle is counted as degraded, still on time.
 *
 * Rules for the code between LOOP-BEGIN and LOOP-END (checked by
 * tests/check_loop_rules.sh): no allocation, no stdio, no sleeping, no blocking
 * message sends, no mutexes. Pulses (MsgSendPulse) do not block.
 */
#include "loop_logic.h"
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-c core] [-p prio] [-s] [-n]\n"
            "  -c core  CPU to run on alone (default 3)\n"
            "  -p prio  SCHED_FIFO priority (default 60)\n"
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
    int prio = 60;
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

    struct ul_shm *shm = ul_shm_open(true);
    if (!shm) { perror("control_loop: shared memory"); return 1; }

    struct rp1_gpio gpio;
    if (!rp1_gpio_open(&gpio, sim_gpio) || !rp1_gpio_output(&gpio, UL_GPIO_TIMING, false)) {
        perror("control_loop: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }

    int wd_coid = -1;
    if (!no_hb) {
        wd_coid = name_open("ul_watchdog", 0);
        if (wd_coid == -1) { perror("control_loop: watchdog not running (start it first)"); return 1; }
    }

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (chid == -1) { perror("control_loop: ChannelCreate"); return 1; }
    int self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1) { perror("control_loop: ConnectAttach"); return 1; }

    if (ul_rt_pin_core(core) != 0) { perror("control_loop: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("control_loop: SCHED_FIFO"); return 1; }
    if (ul_rt_lock_memory(32768) != 0) { perror("control_loop: mlockall"); return 1; }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self_coid, prio, PULSE_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) { perror("control_loop: timer_create"); return 1; }

    /* First tick on a period boundary a little in the future, then every 2 ms. */
    uint64_t t0 = ul_now_ns();
    uint64_t start = (t0 / UL_PERIOD_NS + 10) * UL_PERIOD_NS;
    struct itimerspec its = {
        .it_value = { (time_t)(start / 1000000000ull), (long)(start % 1000000000ull) },
        .it_interval = { 0, (long)UL_PERIOD_NS },
    };
    if (timer_settime(tid, TIMER_ABSTIME, &its, NULL) != 0) { perror("control_loop: timer_settime"); return 1; }

    struct ul_ctl ctl;
    ul_ctl_init(&ctl, atomic_load(&shm->setpoint_mdeg));
    atomic_store(&shm->stats.started_ns, start);
    atomic_store(&shm->pid_loop, (int32_t)getpid());
    atomic_store(&shm->safe_request, 0u);

    printf("control_loop: core %u, SCHED_FIFO %d, period %llu ns, gpio %s, heartbeat %s\n",
           core, prio, (unsigned long long)UL_PERIOD_NS, gpio.simulated ? "simulated" : "RP1",
           no_hb ? "off" : "on");
    fflush(stdout);

    uint64_t last_k = 0;
    uint32_t cmd_n = 0;
    struct _pulse pulse;

    /* LOOP-BEGIN */
    while (!g_stop) {
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1)
            continue; /* EINTR on shutdown */
        if (pulse.code != PULSE_TICK)
            continue;

        uint64_t now = ul_now_ns();
        if (now < start)
            continue;
        uint64_t k = (now - start) / UL_PERIOD_NS + 1; /* tick index we are serving */
        if (k <= last_k)
            continue; /* a queued pulse for a tick already served */
        if (last_k != 0 && k > last_k + 1)
            atomic_fetch_add_explicit(&shm->stats.misses, k - last_k - 1, memory_order_relaxed);
        last_k = k;

        rp1_gpio_set(&gpio, UL_GPIO_TIMING);

        uint64_t tick = start + (k - 1) * UL_PERIOD_NS;
        uint64_t wake = now - tick;
        stat_max(&shm->stats.wake_max_ns, wake);
        uint64_t us = wake / 1000u;
        atomic_fetch_add_explicit(&shm->stats.hist_wake_us[us < UL_HIST_US ? us : UL_HIST_US], 1u,
                                  memory_order_relaxed);

        struct ul_sample s = { 0 };
        struct ul_step_in in;
        in.have_sample = ul_sample_read(&shm->sample, &s, 4);
        in.pos_mdeg = s.pos_mdeg;
        in.sample_t_ns = in.have_sample ? s.t_ns : 0;
        in.now_ns = now;
        in.setpoint_mdeg = atomic_load_explicit(&shm->setpoint_mdeg, memory_order_relaxed);
        in.limit_mdeg = atomic_load_explicit(&shm->advice_limit_mdeg, memory_order_relaxed);

        struct ul_step_out out;
        ul_ctl_step(&ctl, &in, &out);

        if (out.stale)
            atomic_fetch_add_explicit(&shm->stats.degraded, 1u, memory_order_relaxed);
        if (out.enter_safe) {
            atomic_store_explicit(&shm->safe_request, 1u, memory_order_release);
            atomic_fetch_add_explicit(&shm->stats.safe_entries, 1u, memory_order_relaxed);
        }
        if (out.leave_safe)
            atomic_store_explicit(&shm->safe_request, 0u, memory_order_release);
        if (out.write_command) {
            struct ul_command c = { out.target_mdeg, now, ++cmd_n };
            ul_command_write(&shm->command, &c);
        }

        if (wd_coid != -1 && MsgSendPulse(wd_coid, -1, UL_PULSE_HEARTBEAT, (int)(k & 0x7fffffff)) == -1)
            atomic_fetch_add_explicit(&shm->stats.hb_fail, 1u, memory_order_relaxed);

        atomic_fetch_add_explicit(&shm->stats.cycles, 1u, memory_order_relaxed);

        uint64_t end = ul_now_ns();
        stat_max(&shm->stats.work_max_ns, end - now);
        if (end >= tick + UL_PERIOD_NS)
            atomic_fetch_add_explicit(&shm->stats.misses, 1u, memory_order_relaxed);

        rp1_gpio_clr(&gpio, UL_GPIO_TIMING);
    }
    /* LOOP-END */

    timer_delete(tid);
    atomic_store(&shm->pid_loop, 0);
    printf("control_loop: stopped after %llu cycles, %llu missed\n",
           (unsigned long long)atomic_load(&shm->stats.cycles),
           (unsigned long long)atomic_load(&shm->stats.misses));
    return 0;
}
