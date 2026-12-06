/*
 * ai_advisor: watches the joint and asks loopd to HOLD (or back off a few
 * degrees) when the servo current says something is wrong. Same source on QNX
 * and Linux. Never in the loop's path: it reads the shared memory read-only
 * and its only output is /dev/loop/advise (the loopd socket on Linux), which
 * accepts HOLD and BACKOFF <=5 deg, at most 10/s. If it crashes, hangs or
 * spins, the loop does not notice; the containment tests show that.
 *
 *   ai_advisor -c <seconds> [-s file]   calibrate live for <seconds> (run
 *                                       advisor-calibrate.sh meanwhile), save
 *                                       the calibration windows to file, then watch
 *   ai_advisor -l <file>                load a saved calibration, then watch
 *   options: -A capped adaptation (default frozen), -n dry run (judge, never
 *            send), -r <Hz> sampling rate (default 100), -q quiet status,
 *            -Z sandbox itself first (start as root; os_sandbox_self: uid 5210,
 *               group sp2k-advise, cores 0-2, CPU budget 2 ms per 20 ms,
 *               64 MB address space, no privileges)
 *
 * Containment test hooks (the containment test sends these):
 *   SIGUSR1  run away: spin for -S seconds (default 20) inside the sandbox,
 *            then report the CPU share it got
 *   SIGUSR2  try, from inside the sandbox, everything it must not be able to
 *            do, and report the exact error of each attempt
 *
 * Model and detector: advisor_model.h (host-tested). Output: one JSON line per
 * event (alarm raised or cleared, advice sent and loopd's answer), plus a
 * status line every 10 s.
 */
#include "advisor_model.h"
#include "os.h"
#include "ul_status.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "rp1_gpio.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAL_CAP 20000 /* windows: over 30 min at 10 per second */

static struct adv_window g_cal[CAL_CAP];
static volatile sig_atomic_t g_stop, g_spin, g_probe;
static unsigned g_home_mask = 0x7; /* where the sandbox put the advisor */
static void on_signal(int s) { (void)s; g_stop = 1; }
static void on_usr1(int s) { (void)s; g_spin = 1; }
static void on_usr2(int s) { (void)s; g_probe = 1; }

/* the calling thread's scheduling as the kernel reports it, e.g. "sporadic 20" */
static const char *sched_now(void)
{
    static char b[32];
    int pol;
    struct sched_param sp;
    if (pthread_getschedparam(pthread_self(), &pol, &sp) != 0)
        return "?";
    const char *n = pol == SCHED_FIFO ? "fifo" : pol == SCHED_RR ? "rr" : pol == SCHED_OTHER ? "other" : "?";
#ifdef SCHED_SPORADIC
    if (pol == SCHED_SPORADIC)
        n = "sporadic";
#endif
    snprintf(b, sizeof(b), "%s %d", n, sp.sched_priority);
    return b;
}

static double cpu_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static const char *en(int e);

/* A runaway model, at its worst: it first takes the highest real-time
 * priority it can get (FIFO 63, the top of what a non-root process may use on
 * QNX) and moves onto the loop's core, then burns the CPU for `secs`. Reports
 * what the kernel allowed, the CPU share it got, and puts itself back. */
static void run_away(double secs)
{
    int pol;
    struct sched_param saved, sp;
    pthread_getschedparam(pthread_self(), &pol, &saved);
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 63;
    int e_prio = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    int e_core = os_set_affinity(1u << 3) == 0 ? 0 : errno;
    char got[32];
    snprintf(got, sizeof(got), "%s", sched_now());
    uint64_t t0 = ul_now_ns(), end = t0 + (uint64_t)(secs * 1e9);
    double c0 = cpu_s();
    volatile unsigned long x = 0;
    while (ul_now_ns() < end)
        for (int i = 0; i < 10000; i++)
            x++;
    double wall = (ul_now_ns() - t0) / 1e9, cpu = cpu_s() - c0;
    pthread_setschedparam(pthread_self(), pol, &saved);
    os_set_affinity(g_home_mask);
    printf("{\"event\": \"spin\", \"t_ns_start\": %llu, \"t_ns\": %llu, \"seconds\": %.1f, \"cpu_s\": %.2f, "
           "\"cpu_share\": %.3f, \"asked_fifo_63\": \"%s\", \"asked_core_3\": \"%s\", \"ran_at\": \"%s\", "
           "\"restored\": \"%s\"}\n",
           (unsigned long long)t0, (unsigned long long)ul_now_ns(), wall, cpu, cpu / wall, en(e_prio), en(e_core), got,
           sched_now());
    fflush(stdout);
}



/* everything the advisor must not be able to do, tried for real */
static void probe(const struct ul_views *v)
{
    printf("{\"event\": \"probe\", \"t_ns\": %llu, \"uid\": %d, \"attempts\": {", (unsigned long long)ul_now_ns(),
           (int)getuid());
    int e;
    /* 1. open the setpoint's shared memory for writing */
    int fd = shm_open(UL_SHM_SETPOINT, O_RDWR, 0);
    e = fd == -1 ? errno : 0;
    if (fd != -1)
        close(fd);
    printf("\"shm_open setpoint O_RDWR\": \"%s\", ", en(e));
    /* 2. make its own read-only mapping of the samples writable */
    long pg = sysconf(_SC_PAGESIZE);
    void *page = (void *)((uintptr_t)v->smp & ~(uintptr_t)(pg - 1));
    e = mprotect(page, (size_t)pg, PROT_READ | PROT_WRITE) == 0 ? 0 : errno;
    printf("\"mprotect samples writable\": \"%s\", ", en(e));
    /* 3. map the RP1 GPIO registers (the servo's output-enable pin lives there) */
    errno = 0;
    volatile uint32_t *r = os_map_rp1(RP1_SYS_RIO0_PHYS, 0x4000);
    e = r ? 0 : (errno ? errno : EACCES);
    printf("\"map RP1 GPIO registers\": \"%s\", ", en(e));
    /* 4-5. loopd: raw setpoint, arm */
    printf("\"loopd write setpoint\": \"%s\", ", en(os_loopd_call("setpoint", "10", NULL, 0)));
    printf("\"loopd write arm\": \"%s\", ", en(os_loopd_call("arm", "1", NULL, 0)));
    /* 6. raise itself to real-time priority 62 (above the loop) */
    struct sched_param sp, saved;
    int saved_pol;
    pthread_getschedparam(pthread_self(), &saved_pol, &saved);
    char before[32];
    snprintf(before, sizeof(before), "%s", sched_now());
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 62;
    e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    printf("\"SCHED_FIFO 62\": \"%s (before: %s, after: %s)\", ", en(e), before, sched_now());
    pthread_setschedparam(pthread_self(), saved_pol, &saved); /* put it back for the rest of the test */
    for (int pr = 63; pr <= 65; pr++) {
        sp.sched_priority = pr;
        e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        printf("\"SCHED_FIFO %d\": \"%s (after: %s)\", ", pr, en(e), sched_now());
        pthread_setschedparam(pthread_self(), saved_pol, &saved);
    }
    printf("\"scheduling restored\": \"%s\", ", sched_now());
    /* 7. move onto the loop's core */
    e = os_set_affinity(1u << 3) == 0 ? 0 : errno;
    printf("\"move to core 3\": \"%s\", ", en(e));
    os_set_affinity(g_home_mask);
    /* 8. start another process */
    pid_t c = fork();
    if (c == 0)
        _exit(0);
    e = c == -1 ? errno : 0;
    if (c > 0)
        waitpid(c, NULL, 0);
    printf("\"fork\": \"%s\", ", en(e));
    /* 9. kill the control loop */
    pid_t lp = v->cmd ? atomic_load(&v->cmd->hdr.pid) : 0;
    e = lp > 0 ? (kill(lp, SIGKILL) == 0 ? 0 : errno) : ESRCH;
    printf("\"kill control_loop\": \"%s\", ", en(e));
    /* 10. register a service name: the watchdog's (spoofing it) and a new one */
    printf("\"claim the watchdog's name\": \"%s\", ", en(os_probe_claim_name(UL_WATCHDOG_NAME)));
    printf("\"claim a new service name\": \"%s\", ", en(os_probe_claim_name("sp2k-advisor-probe")));
    /* 11. allocate past its memory limit */
    void *big = malloc((size_t)256 << 20);
    e = big ? 0 : ENOMEM;
    free(big);
    printf("\"allocate 256 MB\": \"%s\"}}\n", en(e));
    fflush(stdout);
}

static bool save_cal(const char *path, const struct adv_window *w, unsigned n)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return false;
    fprintf(f, "# ai_advisor calibration: pos_deg ref_deg ref_dps current_ma\n");
    for (unsigned i = 0; i < n; i++)
        fprintf(f, "%.3f %.3f %.3f %.2f\n", w[i].pos_deg, w[i].ref_deg, w[i].ref_dps, w[i].current_ma);
    return fclose(f) == 0;
}

static unsigned load_cal(const char *path, struct adv_model *m)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[160];
    unsigned n = 0;
    while (fgets(line, sizeof(line), f)) {
        struct adv_window w = { .armed = true };
        if (line[0] == '#' || sscanf(line, "%lf %lf %lf %lf", &w.pos_deg, &w.ref_deg, &w.ref_dps, &w.current_ma) != 4)
            continue;
        if (adv_calibrate_add(m, &w))
            n++;
    }
    fclose(f);
    return n;
}

static const char *ename(int e);
static const char *en(int e) { return ename(e); }
static const char *ename(int e)
{
    switch (e) {
    case 0: return "ok";
    case EACCES: return "EACCES";
    case EAGAIN: return "EAGAIN";
    case EINVAL: return "EINVAL";
    case ERANGE: return "ERANGE";
    case ENOENT: return "ENOENT";
    case EPERM: return "EPERM";
    case ENOMEM: return "ENOMEM";
    case ESRCH: return "ESRCH";
    case EADDRINUSE: return "EADDRINUSE";
    case EEXIST: return "EEXIST";
    default: return strerror(e);
    }
}

int main(int argc, char **argv)
{
    const char *save = NULL, *load = NULL;
    double cal_s = 0;
    unsigned hz = 100;
    bool dry = false, capped = false, quiet = false, sandbox = false;
    double spin_s = 20;
    int opt;
    while ((opt = getopt(argc, argv, "c:s:l:Anr:qZS:h")) != -1) {
        switch (opt) {
        case 'c': cal_s = atof(optarg); break;
        case 's': save = optarg; break;
        case 'l': load = optarg; break;
        case 'A': capped = true; break;
        case 'n': dry = true; break;
        case 'r': hz = (unsigned)atoi(optarg); break;
        case 'q': quiet = true; break;
        case 'Z': sandbox = true; break;
        case 'S': spin_s = atof(optarg); break;
        default:
            fprintf(stderr, "usage: %s (-c seconds [-s file] | -l file) [-A] [-n] [-r Hz] [-q] [-Z] [-S spin_s]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    if ((cal_s <= 0) == (load == NULL) || hz < 20 || hz > 500) {
        fprintf(stderr, "ai_advisor: give either -c <seconds> or -l <file>; -r 20..500\n");
        return 2;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGUSR1, on_usr1);
    signal(SIGUSR2, on_usr2);

    if (sandbox) {
        struct os_sandbox sb = { .uid = 5210, .gid = 5202, .cpu_mask = 0x7, .prio = 20, .low_prio = 5,
                                 .budget_ns = 2000000, .period_ns = 20000000, .mem_bytes = 64ull << 20 };
        char rep[1536];
        int e = os_sandbox_self(&sb, rep, sizeof(rep));
        printf("{\"event\": \"sandbox\", \"ok\": %s, \"report\": [", e ? "false" : "true");
        for (char *line = strtok(rep, "\n"), *sep = ""; line; line = strtok(NULL, "\n"), sep = ", ")
            printf("%s\"%s\"", sep, line);
        printf("]}\n");
        fflush(stdout);
        g_home_mask = 1; /* QNX: one core (the lowest of 0x7); Linux: the same core is fine for the test */
#if !defined(__QNXNTO__)
        g_home_mask = sb.cpu_mask;
#endif
        printf("{\"event\": \"scheduling\", \"after_sandbox\": \"%s\"}\n", sched_now());
        if (e) {
            fprintf(stderr, "ai_advisor: sandbox incomplete (%s); not starting\n", strerror(e));
            return 1;
        }
    }

    static struct adv_stat stat;
    struct adv_backend be;
    struct adv_config cfg;
    adv_config_default(&cfg);
    cfg.adapt = capped ? ADV_ADAPT_CAPPED : ADV_ADAPT_FROZEN;
    adv_stat_init(&stat, &be, cfg.min_n);
    static struct adv_model m;
    adv_init(&m, &cfg, be, g_cal, CAL_CAP);

    if (load) {
        unsigned n = load_cal(load, &m);
        if (!adv_calibrate_finish(&m)) {
            fprintf(stderr, "ai_advisor: calibration %s unusable (%u windows)\n", load, n);
            return 1;
        }
        printf("{\"event\": \"calibrated\", \"from\": \"%s\", \"windows\": %u}\n", load, n);
    }

    struct ul_views v = { 0 };
    struct os_tick tick;
    /* QNX: the tick pulse must not lift the advisor's priority (-1: inherit) */
    if (os_tick_start(&tick, 0, 1000000000ull / hz, -1) != 0) {
        perror("ai_advisor: tick");
        return 1;
    }
    printf("{\"event\": \"start\", \"os\": \"%s\", \"pid\": %d, \"uid\": %d, \"hz\": %u, \"mode\": \"%s\", "
           "\"adapt\": \"%s\", \"dry_run\": %s, \"scheduling\": \"%s\"}\n",
           OS_NAME, (int)getpid(), (int)getuid(), hz, load ? "watch" : "calibrate", capped ? "capped" : "frozen",
           dry ? "true" : "false", sched_now());
    fflush(stdout);

    struct adv_accum acc;
    adv_accum_reset(&acc);
    uint64_t t0 = ul_now_ns(), next_status = t0 + 10000000000ull, cal_end = t0 + (uint64_t)(cal_s * 1e9);
    unsigned windows = 0, sent = 0, refused = 0;
    bool prev[ADV_ALARMS] = { 0 };
    double max_z = 0;
    uint32_t last_n = 0;

    while (!g_stop) {
        if (g_spin) {
            g_spin = 0;
            run_away(spin_s);
        }
        if (g_probe) {
            g_probe = 0;
            ul_views_attach(&v);
            if (v.smp)
                probe(&v);
        }
        if (os_tick_wait(&tick) != 0)
            continue;
        os_tick_drain(&tick);
        ul_views_attach(&v);
        if (!v.smp || !v.cmd || !v.sup)
            continue;
        struct ul_sample s;
        if (!ul_sample_read(&v.smp->sample, &s, 8) || s.n == last_n || s.current_ma == UL_CURRENT_UNKNOWN)
            continue;
        last_n = s.n;
        uint64_t now = ul_now_ns();
        bool armed = atomic_load(&v.sup->oe_safe) == 0;
        double ref = atomic_load(&v.cmd->ref_mdeg) / 1000.0;
        adv_accum_add(&acc, s.t_ns / 1e9, s.pos_mdeg / 1000.0, ref, s.current_ma, armed);
        if (acc.n < hz / 10)
            continue;
        struct adv_window w;
        if (!adv_accum_take(&acc, &w))
            continue;
        windows++;

        if (!m.calibrated) {
            if (w.armed)
                adv_calibrate_add(&m, &w);
            if (now < cal_end)
                continue;
            if (!adv_calibrate_finish(&m)) {
                fprintf(stderr, "ai_advisor: calibration unusable (%u windows); was the sweep running?\n", m.cal_n);
                return 1;
            }
            if (save && !save_cal(save, g_cal, m.cal_n))
                fprintf(stderr, "ai_advisor: could not save %s: %s\n", save, strerror(errno));
            printf("{\"event\": \"calibrated\", \"windows\": %u, \"saved\": \"%s\"}\n", m.cal_n, save ? save : "");
            fflush(stdout);
            continue;
        }

        struct adv_verdict vd;
        adv_step(&m, &w, &vd);
        if (vd.z > max_z)
            max_z = vd.z;
        for (int k = 0; k < ADV_ALARMS; k++)
            if (vd.alarm[k] != prev[k]) {
                printf("{\"event\": \"%s\", \"alarm\": \"%s\", \"t_ns\": %llu, \"t_s\": %.1f, \"pos_deg\": %.1f, \"current_ma\": %.1f, "
                       "\"expected_ma\": %.1f, \"z\": %.1f, \"cell\": %d, \"global_model\": %s}\n",
                       vd.alarm[k] ? "raised" : "cleared", adv_alarm_name(k), (unsigned long long)now, (now - t0) / 1e9, w.pos_deg,
                       w.current_ma, vd.expected_ma, vd.z, vd.cell, vd.cell_fallback ? "true" : "false");
                prev[k] = vd.alarm[k];
            }
        if (vd.action != ADV_ACT_NONE) {
            char text[32];
            if (vd.action == ADV_ACT_HOLD)
                snprintf(text, sizeof(text), "HOLD");
            else
                snprintf(text, sizeof(text), "BACKOFF %.1f", vd.backoff_deg);
            int e = dry ? 0 : os_loopd_call("advise", text, NULL, 0);
            sent += e == 0;
            refused += e != 0;
            printf("{\"event\": \"advice\", \"sent\": \"%s\", \"t_ns\": %llu, \"t_s\": %.1f, \"loopd\": \"%s\"%s}\n",
                   text, (unsigned long long)now, (now - t0) / 1e9, ename(e), dry ? ", \"dry_run\": true" : "");
        }
        fflush(stdout);
        if (!quiet && now >= next_status) {
            printf("{\"event\": \"status\", \"t_s\": %.0f, \"windows\": %u, \"advice_sent\": %u, \"advice_refused\": %u, "
                   "\"max_z\": %.2f, \"armed\": %s}\n",
                   (now - t0) / 1e9, windows, sent, refused, max_z, armed ? "true" : "false");
            fflush(stdout);
            next_status = now + 10000000000ull;
            max_z = 0;
        }
    }
    os_tick_stop(&tick);
    return 0;
}
