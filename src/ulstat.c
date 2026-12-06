/*
 * ulstat: print the loop's counters once a second (read-only view of shared memory).
 *   ulstat         live view until Ctrl-C
 *   ulstat -1      one line and exit
 */
#include "ul_shm.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned percentile_us(struct ul_shm *s, double q)
{
    uint64_t total = 0;
    for (unsigned i = 0; i <= UL_HIST_US; i++)
        total += atomic_load(&s->stats.hist_wake_us[i]);
    if (total == 0)
        return 0;
    uint64_t want = (uint64_t)(q * (double)total);
    uint64_t acc = 0;
    for (unsigned i = 0; i <= UL_HIST_US; i++) {
        acc += atomic_load(&s->stats.hist_wake_us[i]);
        if (acc >= want)
            return i;
    }
    return UL_HIST_US;
}

int main(int argc, char **argv)
{
    bool once = argc > 1 && strcmp(argv[1], "-1") == 0;
    struct ul_shm *s = ul_shm_open(false);
    if (!s) {
        perror("ulstat: shared memory (is the stack running?)");
        return 1;
    }
    for (;;) {
        struct ul_sample smp = { 0 };
        bool ok = ul_sample_read(&s->sample, &smp, 8);
        uint64_t now = ul_now_ns();
        printf("cycles %llu  missed %llu  degraded %llu  safe-entries %llu  OE %s  "
               "wake max %llu us p99 %u us  work max %llu us  sample age %s%llu us  pos %d.%03d deg  %d mA\n",
               (unsigned long long)atomic_load(&s->stats.cycles),
               (unsigned long long)atomic_load(&s->stats.misses),
               (unsigned long long)atomic_load(&s->stats.degraded),
               (unsigned long long)atomic_load(&s->stats.safe_entries),
               atomic_load(&s->oe_safe) ? "safe" : "on",
               (unsigned long long)(atomic_load(&s->stats.wake_max_ns) / 1000),
               percentile_us(s, 0.99),
               (unsigned long long)(atomic_load(&s->stats.work_max_ns) / 1000),
               ok ? "" : "n/a ", ok && now > smp.t_ns ? (unsigned long long)((now - smp.t_ns) / 1000) : 0ull,
               smp.pos_mdeg / 1000, (smp.pos_mdeg < 0 ? -smp.pos_mdeg : smp.pos_mdeg) % 1000, smp.current_ma);
        fflush(stdout);
        if (once)
            return 0;
        sleep(1);
    }
}
