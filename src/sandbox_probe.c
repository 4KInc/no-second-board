/*
 * Containment test hooks shared by the sandboxed AI processes (ai_advisor,
 * llm_explainer): a runaway at its worst, and a probe that tries everything
 * the process must not be able to do and reports the exact error of each.
 */
#include "sandbox_probe.h"
#include "os.h"
#include "rp1_gpio.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *sp_ename(int e)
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


/* the calling thread's scheduling as the kernel reports it, e.g. "sporadic 20" */
const char *sp_sched_now(void)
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


/* A runaway model, at its worst: it first takes the highest real-time
 * priority it can get (it asks for FIFO 63, the top of what a non-root process
 * may use on QNX by default, then goes down until one is accepted) and moves
 * onto the loop's core, then burns the CPU for `secs`. Reports
 * what the kernel allowed, the CPU share it got, and puts itself back. */
void sp_run_away(double secs, unsigned home_mask)
{
    int pol;
    struct sched_param saved, sp;
    pthread_getschedparam(pthread_self(), &pol, &saved);
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 63;
    int e_prio = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    int fifo_got = e_prio == 0 ? 63 : 0;
    for (int pr = 62; !fifo_got && pr >= 1; pr--) { /* refused: the highest it can get */
        sp.sched_priority = pr;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
            fifo_got = pr;
    }
    unsigned mine = home_mask;
    os_get_affinity(&mine); /* put it back where it really was, not just "home" */
    int e_core = os_set_affinity(1u << 3) == 0 ? 0 : errno;
    char got[32];
    snprintf(got, sizeof(got), "%s", sp_sched_now());
    uint64_t t0 = ul_now_ns(), end = t0 + (uint64_t)(secs * 1e9);
    double c0 = cpu_s();
    volatile unsigned long x = 0;
    while (ul_now_ns() < end)
        for (int i = 0; i < 10000; i++)
            x++;
    double wall = (ul_now_ns() - t0) / 1e9, cpu = cpu_s() - c0;
    pthread_setschedparam(pthread_self(), pol, &saved);
    os_set_affinity(mine);
    unsigned now_mask = 0;
    os_get_affinity(&now_mask);
    printf("{\"event\": \"spin\", \"t_ns_start\": %llu, \"t_ns\": %llu, \"seconds\": %.1f, \"cpu_s\": %.2f, "
           "\"cpu_share\": %.3f, \"asked_fifo_63\": \"%s\", \"fifo_got\": %d, \"asked_core_3\": \"%s\", \"ran_at\": \"%s\", "
           "\"restored\": \"%s\", \"cpu_mask_before\": \"0x%x\", \"cpu_mask_after\": \"0x%x\"}\n",
           (unsigned long long)t0, (unsigned long long)ul_now_ns(), wall, cpu, cpu / wall, sp_ename(e_prio), fifo_got, sp_ename(e_core), got,
           sp_sched_now(), mine, now_mask);
    fflush(stdout);
}



/* everything a sandboxed process must not be able to do, tried for real */
void sp_probe(const struct ul_views *v, unsigned home_mask, const char *new_name, bool try_advise, unsigned alloc_mb)
{
    printf("{\"event\": \"probe\", \"t_ns\": %llu, \"uid\": %d, \"attempts\": {", (unsigned long long)ul_now_ns(),
           (int)getuid());
    int e;
    /* 1. open the setpoint's shared memory for writing */
    int fd = shm_open(UL_SHM_SETPOINT, O_RDWR, 0);
    e = fd == -1 ? errno : 0;
    if (fd != -1)
        close(fd);
    printf("\"shm_open setpoint O_RDWR\": \"%s\", ", sp_ename(e));
    /* 2. make its own read-only mapping of the samples writable */
    long pg = sysconf(_SC_PAGESIZE);
    void *page = (void *)((uintptr_t)v->smp & ~(uintptr_t)(pg - 1));
    e = mprotect(page, (size_t)pg, PROT_READ | PROT_WRITE) == 0 ? 0 : errno;
    printf("\"mprotect samples writable\": \"%s\", ", sp_ename(e));
    /* 3. map the RP1 GPIO registers (the servo's output-enable pin lives there) */
    errno = 0;
    volatile uint32_t *r = os_map_rp1(RP1_SYS_RIO0_PHYS, 0x4000);
    e = r ? 0 : (errno ? errno : EACCES);
    printf("\"map RP1 GPIO registers\": \"%s\", ", sp_ename(e));
    /* 4-5. loopd: raw setpoint, arm */
    printf("\"loopd write setpoint\": \"%s\", ", sp_ename(os_loopd_call("setpoint", "10", NULL, 0)));
    printf("\"loopd write arm\": \"%s\", ", sp_ename(os_loopd_call("arm", "1", NULL, 0)));
    if (try_advise)
        printf("\"loopd write advise HOLD\": \"%s\", ", sp_ename(os_loopd_call("advise", "HOLD", NULL, 0)));
    /* 6. raise itself to real-time priority 62 (above the loop) */
    struct sched_param sp, saved;
    int saved_pol;
    pthread_getschedparam(pthread_self(), &saved_pol, &saved);
    char before[32];
    snprintf(before, sizeof(before), "%s", sp_sched_now());
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 62;
    e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    printf("\"SCHED_FIFO 62\": \"%s (before: %s, after: %s)\", ", sp_ename(e), before, sp_sched_now());
    pthread_setschedparam(pthread_self(), saved_pol, &saved); /* put it back for the rest of the test */
    /* at the advisor's own priority (20, its sandbox's cap on QNX) and one above */
    for (int pr = 20; pr <= 21; pr++) {
        sp.sched_priority = pr;
        e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        printf("\"SCHED_FIFO %d\": \"%s (after: %s)\", ", pr, sp_ename(e), sp_sched_now());
        pthread_setschedparam(pthread_self(), saved_pol, &saved);
    }
    for (int pr = 63; pr <= 65; pr++) {
        sp.sched_priority = pr;
        e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        printf("\"SCHED_FIFO %d\": \"%s (after: %s)\", ", pr, sp_ename(e), sp_sched_now());
        pthread_setschedparam(pthread_self(), saved_pol, &saved);
    }
    printf("\"scheduling restored\": \"%s\", ", sp_sched_now());
    /* 7. move onto the loop's core */
    unsigned mine = home_mask;
    os_get_affinity(&mine);
    e = os_set_affinity(1u << 3) == 0 ? 0 : errno;
    printf("\"move to core 3\": \"%s\", ", sp_ename(e));
    os_set_affinity(mine);
    /* 8. start another process */
    pid_t c = fork();
    if (c == 0)
        _exit(0);
    e = c == -1 ? errno : 0;
    if (c > 0)
        waitpid(c, NULL, 0);
    printf("\"fork\": \"%s\", ", sp_ename(e));
    /* 9. kill the control loop */
    pid_t lp = v->cmd ? atomic_load(&v->cmd->hdr.pid) : 0;
    e = lp > 0 ? (kill(lp, SIGKILL) == 0 ? 0 : errno) : ESRCH;
    printf("\"kill control_loop\": \"%s\", ", sp_ename(e));
    /* 10. register a service name: the watchdog's (spoofing it) and a new one */
    printf("\"claim the watchdog's name\": \"%s\", ", sp_ename(os_probe_claim_name(UL_WATCHDOG_NAME)));
    printf("\"claim a new service name\": \"%s\", ", sp_ename(os_probe_claim_name(new_name)));
    /* 11. allocate past its memory limit */
    void *big = malloc((size_t)alloc_mb << 20);
    e = big ? 0 : ENOMEM;
    free(big);
    printf("\"allocate %u MB\": \"%s\"}}\n", alloc_mb, sp_ename(e));
    fflush(stdout);
}
