/*
 * jointd: the only process that talks to the I2C bus.
 *
 * Every sample period it reads the joint angle and servo current, publishes
 * them to shared memory with a timestamp, and applies the newest command from
 * the control loop to the servo. If jointd (or the I2C driver under it) dies,
 * samples stop, the loop sees stale input and the watchdog de-energizes the
 * servo. jointd can be restarted at any time and re-initializes every chip.
 *
 * Backends:
 *   -f  fake: a simulated servo, for running the stack before the parts arrive
 *   (default) i2c: PCA9685 + ADS1115 + INA219 on /dev/i2c1 (day 4)
 */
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
    int opt;
    while ((opt = getopt(argc, argv, "fp:h")) != -1) {
        switch (opt) {
        case 'f': fake = true; break;
        case 'p': prio = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-f] [-p prio]\n  -f  fake servo (no I2C)\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    if (!fake) {
        fprintf(stderr, "jointd: the I2C backend lands on day 4 with the parts; use -f for now\n");
        return 2;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct ul_shm *shm = ul_shm_open(true);
    if (!shm) { perror("jointd: shared memory"); return 1; }

    if (ul_rt_runmask(0x7u) != 0) { perror("jointd: runmask"); return 1; } /* cores 0-2, never the loop's */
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

    struct fake_servo f = { atomic_load(&shm->setpoint_mdeg), 0 };
    struct ul_sample last;
    if (ul_sample_read(&shm->sample, &last, 4))
        f.pos_mdeg = last.pos_mdeg; /* restarted: continue from where the joint was */
    uint32_t n = 0;
    atomic_store(&shm->pid_jointd, (int32_t)getpid());
    printf("jointd: fake servo, %llu ns sample period, SCHED_FIFO %d\n", (unsigned long long)SAMPLE_PERIOD_NS, prio);
    fflush(stdout);

    int32_t target = (int32_t)f.pos_mdeg;
    struct _pulse p;
    while (!g_stop) {
        if (MsgReceivePulse(chid, &p, sizeof(p), NULL) == -1)
            continue;
        struct ul_command c;
        if (ul_command_read(&shm->command, &c, 4))
            target = c.target_mdeg;
        bool powered = atomic_load_explicit(&shm->oe_safe, memory_order_acquire) == 0;

        struct ul_sample s;
        fake_step(&f, target, powered, &s);
        s.t_ns = ul_now_ns();
        s.n = ++n;
        ul_sample_write(&shm->sample, &s);
    }

    atomic_store(&shm->pid_jointd, 0);
    printf("jointd: stopped after %u samples\n", n);
    return 0;
}
