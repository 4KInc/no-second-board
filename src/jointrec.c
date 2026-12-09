/*
 * jointrec: record the joint as the stack sees it, for the advisor's detection
 * trials (scripts/target/detect-trials.sh). Read-only: it maps the shared
 * objects the way ulstat does and never writes anything the stack reads.
 *
 *   jointrec <seconds> [poll_us]   one CSV line per new jointd sample, to stdout
 *                                  (default poll 300 us; jointd samples every 1.16 ms)
 *   jointrec -t                    print CLOCK_MONOTONIC now in ns and exit, so a
 *                                  script can timestamp its phases on the same clock
 *
 * Columns: t_ns (the sample's own time), n (jointd's sample count), pos_mdeg,
 * current_ma (empty if not measured), ref_mdeg (the loop's rate-limited
 * reference), target_mdeg (the loop's last command), setpoint_mdeg (loopd's;
 * a HOLD from the advisor shows up here), oe_safe (1 = outputs cut).
 * SIGTERM or SIGINT ends the recording early and keeps it.
 * Run it at an ordinary priority off the loop's core (the script uses
 * `on -C 0` on QNX, `taskset -c 0` on Linux).
 */
#include "ul_shm.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "-t") == 0) {
        printf("%llu\n", (unsigned long long)ul_now_ns());
        return 0;
    }
    if (argc < 2) {
        fprintf(stderr, "usage: jointrec <seconds> [poll_us] | jointrec -t\n");
        return 2;
    }
    double secs = atof(argv[1]);
    long poll_us = argc > 2 ? atol(argv[2]) : 300;
    if (secs <= 0 || poll_us < 50 || poll_us > 100000) {
        fprintf(stderr, "jointrec: seconds > 0, poll_us 50..100000\n");
        return 2;
    }
    const struct ul_samples_shm *smp = ul_shm_attach(UL_SHM_SAMPLES, sizeof(*smp), 2000);
    const struct ul_commands_shm *cmd = ul_shm_attach(UL_SHM_COMMANDS, sizeof(*cmd), 2000);
    const struct ul_setpoint_shm *spt = ul_shm_attach(UL_SHM_SETPOINT, sizeof(*spt), 2000);
    const struct ul_supervisor_shm *sup = ul_shm_attach(UL_SHM_SUPERVISOR, sizeof(*sup), 2000);
    if (!smp || !cmd || !spt || !sup) {
        fprintf(stderr, "jointrec: shared objects missing (is the stack running?)\n");
        return 1;
    }
    signal(SIGTERM, on_signal); /* stop early, keeping everything recorded */
    signal(SIGINT, on_signal);
    static char buf[1 << 20];
    setvbuf(stdout, buf, _IOFBF, sizeof(buf));
    printf("t_ns,n,pos_mdeg,current_ma,ref_mdeg,target_mdeg,setpoint_mdeg,oe_safe\n");
    uint64_t end = ul_now_ns() + (uint64_t)(secs * 1e9);
    uint32_t last_n = 0;
    unsigned long lines = 0, misses = 0;
    struct timespec nap = { 0, poll_us * 1000L };
    while (!g_stop && ul_now_ns() < end) {
        struct ul_sample s;
        if (ul_sample_read(&smp->sample, &s, 8) && s.n != last_n) {
            if (last_n && s.n != last_n + 1)
                misses += s.n - last_n - 1;
            last_n = s.n;
            struct ul_command c = { 0 };
            bool have_c = ul_command_read(&cmd->command, &c, 8);
            printf("%llu,%u,%d,", (unsigned long long)s.t_ns, s.n, s.pos_mdeg);
            if (s.current_ma != UL_CURRENT_UNKNOWN)
                printf("%d", s.current_ma);
            printf(",%d,", atomic_load(&cmd->ref_mdeg));
            if (have_c)
                printf("%d", c.target_mdeg);
            printf(",%d,%u\n", atomic_load(&spt->setpoint_mdeg), atomic_load(&sup->oe_safe));
            lines++;
        }
        nanosleep(&nap, NULL);
    }
    fflush(stdout);
    fprintf(stderr, "jointrec: %lu samples recorded, %lu skipped between polls\n", lines, misses);
    return 0;
}
