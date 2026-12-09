/*
 * staleprobe: why does the loop see a stale sample on time? Read-only: it
 * reads jointd's sample the way control_loop does (ul_sample_read, 4 tries,
 * fresh = now >= t_ns && now - t_ns <= UL_STALE_NS), at the loop's rate, on
 * another core, and counts each cause separately:
 *   read_fail  the seqlock read gave up (writer mid-write, 4 tries)
 *   old        the newest sample is older than UL_STALE_NS
 *   ahead      the sample's t_ns is later than `now` read just before it
 *              (the loop's order: clock first, then sample)
 *   ahead_after   ... and later than the clock read just after it too:
 *              possible only if jointd's core and ours disagree on the time
 * After a failed read it keeps reading (up to 500 us) to see how long the
 * writer stayed mid-write, and how far the sample it then got was stamped
 * from our wake-up (near 0 = jointd woke when we did).
 *
 *   staleprobe <seconds> [core] [prio]     default core 2, SCHED_FIFO 79
 * Prints one JSON line. Run as root beside a running stack.
 */
#include "os.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: staleprobe <seconds> [core] [prio]\n");
        return 2;
    }
    double secs = atof(argv[1]);
    unsigned core = argc > 2 ? (unsigned)atoi(argv[2]) : 2;
    int prio = argc > 3 ? atoi(argv[3]) : UL_PRIO_LOOP - 1;
    if (secs <= 0 || core == 3 || prio >= UL_PRIO_LOOP) {
        fprintf(stderr, "staleprobe: seconds > 0, never core 3, priority below the loop's %d\n", UL_PRIO_LOOP);
        return 2;
    }
    const struct ul_samples_shm *smp = ul_shm_attach(UL_SHM_SAMPLES, sizeof(*smp), 2000);
    if (!smp) {
        fprintf(stderr, "staleprobe: no samples object (is the stack running?)\n");
        return 1;
    }
    if (ul_rt_pin_core(core) != 0 || ul_rt_fifo(prio) != 0) {
        perror("staleprobe: core/priority");
        return 1;
    }
    struct os_tick tick;
    if (os_tick_start(&tick, 0, UL_PERIOD_NS, prio) != 0) {
        perror("staleprobe: tick");
        return 1;
    }
    unsigned long reads = 0, read_fail = 0, old = 0, ahead = 0, ahead_after = 0, stale = 0;
    uint64_t ahead_max = 0, ahead_after_max = 0, age_max = 0;
    uint64_t fail_wait_max = 0, fail_wait_sum = 0, fail_gaveup = 0;
    unsigned long fail_stamp_hist[6] = { 0 }; /* |t_ns - now|: <5, <20, <100, <500, <2000 us, more */
    uint64_t end = ul_now_ns() + (uint64_t)(secs * 1e9);
    while (ul_now_ns() < end) {
        if (os_tick_wait(&tick) != 0)
            continue;
        struct ul_sample s = { 0 };
        uint64_t now = ul_now_ns();
        bool ok = ul_sample_read(&smp->sample, &s, 4);
        uint64_t after = ul_now_ns();
        reads++;
        if (!ok) {
            read_fail++;
            stale++;
            struct ul_sample s2;
            uint64_t t0 = ul_now_ns(), w;
            bool got = false;
            while ((w = ul_now_ns() - t0) < 500000)
                if (ul_sample_read(&smp->sample, &s2, 1)) {
                    got = true;
                    break;
                }
            if (!got) {
                fail_gaveup++;
                continue;
            }
            fail_wait_sum += w;
            if (w > fail_wait_max)
                fail_wait_max = w;
            uint64_t d = s2.t_ns > now ? s2.t_ns - now : now - s2.t_ns;
            unsigned b = d < 5000 ? 0 : d < 20000 ? 1 : d < 100000 ? 2 : d < 500000 ? 3 : d < 2000000 ? 4 : 5;
            fail_stamp_hist[b]++;
            continue;
        }
        if (s.t_ns > now) {
            ahead++;
            stale++;
            if (s.t_ns - now > ahead_max)
                ahead_max = s.t_ns - now;
            if (s.t_ns > after) {
                ahead_after++;
                if (s.t_ns - after > ahead_after_max)
                    ahead_after_max = s.t_ns - after;
            }
            continue;
        }
        uint64_t age = now - s.t_ns;
        if (age > age_max)
            age_max = age;
        if (age > UL_STALE_NS) {
            old++;
            stale++;
        }
    }
    printf("{\"os\": \"%s\", \"core\": %u, \"prio\": %d, \"reads\": %lu, \"stale\": %lu, \"read_fail\": %lu, \"old\": %lu, "
           "\"ahead\": %lu, \"ahead_max_ns\": %llu, \"ahead_after\": %lu, \"ahead_after_max_ns\": %llu, "
           "\"age_max_us\": %.1f, \"fail_wait_max_us\": %.2f, \"fail_wait_mean_us\": %.2f, \"fail_gaveup\": %llu, "
           "\"fail_stamp_us\": {\"<5\": %lu, \"5-20\": %lu, \"20-100\": %lu, \"100-500\": %lu, \"500-2000\": %lu, \">2000\": %lu}}\n",
           OS_NAME, core, prio, reads, stale, read_fail, old, ahead, (unsigned long long)ahead_max, ahead_after,
           (unsigned long long)ahead_after_max, age_max / 1e3, fail_wait_max / 1e3,
           read_fail ? fail_wait_sum / 1e3 / (double)(read_fail - fail_gaveup ? read_fail - fail_gaveup : 1) : 0.0,
           (unsigned long long)fail_gaveup, fail_stamp_hist[0], fail_stamp_hist[1], fail_stamp_hist[2], fail_stamp_hist[3],
           fail_stamp_hist[4], fail_stamp_hist[5]);
    return 0;
}
