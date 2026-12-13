/*
 * fault_injector: breaks things on purpose and marks the instant on a GPIO
 * pin, so the logic analyzer measures fault -> OE (time-to-safe) externally.
 *
 *   fault_injector crash  <target>   SIGSEGV: the process dies as if it faulted
 *   fault_injector freeze <target>   SIGSTOP: the process hangs (still alive, holds its resources)
 *   fault_injector thaw   <target>   SIGCONT
 *   fault_injector kill   <target>   SIGKILL
 *   fault_injector spin   <seconds>  busy threads at FIFO 75 on cores 0, 1, 2 (never the loop's core 3)
 *   fault_injector load   <seconds> [dir] [-a core] [-k mem|disk]
 *                                    ordinary-priority background load, the same on QNX and Linux:
 *                                    4 unpinned threads streaming through 32 MB each (cache and
 *                                    memory-bus pressure) and 1 thread writing 1 MB blocks to
 *                                    <dir> (default .) with fsync every 4 MB (SD card + interrupts).
 *                                    Unpinned on purpose: each OS places them as it is configured.
 *                                    -k mem|disk: only the memory threads, or only the
 *                                    disk writer (to see which part slows the loop).
 *                                    -a core: pin every load thread to the other cores instead
 *                                    (QNX's way to keep work off the loop's core; QNX 8 takes a
 *                                    runmask of one CPU, so each thread gets one core).
 *
 *   fault_injector llm    <seconds> <llm dir>
 *                                    realistic AI load: a small language model (llama.cpp's
 *                                    llama-completion and model.gguf in <llm dir>) generating
 *                                    text back to back for <seconds>, at an ordinary priority,
 *                                    3 threads, never on the loop's core 3: the process mask is
 *                                    cores 0-2 (Linux) or core 0 (QNX 8, which takes one core or
 *                                    all), and llama.cpp pins each worker to one of cores 0-2
 *                                    (-C 7 --cpu-strict 1). Each generation's timings go to
 *                                    <llm dir>/llm-load.log.
 *
 *   fault_injector fault <crash|freeze|kill> <target> [-w path] [-h hold_ms] [-n name]
 *                                    one measured fault for the fault campaign: snapshot,
 *                                    marker + signal, then (freeze) hold and SIGKILL, then
 *                                    wait (1 ms polling, up to 5 s) for the process to die
 *                                    and for its replacement: a new pid in its shared-memory
 *                                    header (stack processes) or `path` opening again
 *                                    (drivers, -w: the new driver is serving), or a new
 *                                    process with the same program name (-p name: processes
 *                                    with neither, e.g. ai_advisor). Prints one
 *                                    JSON line: fault time, death, back, recovery time (from
 *                                    the end of the fault: the signal for a crash or kill,
 *                                    the SIGKILL that ends a freeze), trip time (time to
 *                                    safe), and the loop's missed and degraded cycles
 *                                    across the fault. All times are CLOCK_MONOTONIC on
 *                                    this machine, polled every 1 ms.
 *
 *   fault_injector fault sensor_implausible jointd [-h hold_ms]
 *                                    an implausible angle reading (needs jointd_test, the
 *                                    test build, on the real joint): marker, SIGUSR1 to
 *                                    jointd (every reading then comes out as if the wiper
 *                                    were shorted to ground), hold (500 ms), SIGUSR2 (the
 *                                    reading is restored). Prints the same JSON line, plus
 *                                    jointd's own detection time and the readings it
 *                                    rejected; "back" is jointd publishing plausible
 *                                    readings again after the SIGUSR2.
 *
 *   fault_injector fake <wall <deg> | load <mA> | powerlost | none>
 *                                    a fault in the fake servo (jointd -f, fake_servo.h):
 *                                    writes the spec to FAKE_FAULT_PATH, toggles the
 *                                    marker, signals jointd (SIGUSR1; none: SIGUSR2)
 *
 * <target>: jointd | control_loop | watchdog | loopd | <pid>
 * (for a BSP driver pass its pid, e.g. from `pidin ar | grep i2c-dwc-rpi5`).
 * Add -s as the last argument to simulate the marker pin.
 */
#include "fake_servo.h"
#include "os.h"
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_status.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

static struct rp1_gpio g_gpio;

static void mark(void)
{
    rp1_gpio_toggle(&g_gpio, UL_GPIO_MARKER);
}

static pid_t resolve(const char *target)
{
    if (isdigit((unsigned char)target[0]))
        return (pid_t)atoi(target);
    struct ul_views v = { 0 };
    ul_views_attach(&v);
    if (strcmp(target, "jointd") == 0 && v.smp)
        return atomic_load(&v.smp->hdr.pid);
    if (strcmp(target, "control_loop") == 0 && v.cmd)
        return atomic_load(&v.cmd->hdr.pid);
    if (strcmp(target, "watchdog") == 0 && v.sup)
        return atomic_load(&v.sup->hdr.pid);
    if (strcmp(target, "loopd") == 0 && v.spt)
        return atomic_load(&v.spt->hdr.pid);
    return 0;
}

static int signal_target(const char *verb, int sig, const char *target)
{
    pid_t pid = resolve(target);
    if (pid <= 0) {
        fprintf(stderr, "fault_injector: %s is not running\n", target);
        return 1;
    }
    mark(); /* the marker edge is the instant of the fault */
    if (kill(pid, sig) != 0) {
        fprintf(stderr, "fault_injector: %s %s (%d): %s\n", verb, target, (int)pid, strerror(errno));
        return 1;
    }
    printf("fault_injector: %s %s (pid %d), marker toggled\n", verb, target, (int)pid);
    return 0;
}

/* pid of a running process whose program is `name` (basename), other than
 * `not`: QNX /proc/<pid>/exefile, Linux /proc/<pid>/comm. 0 if none. */
static pid_t pid_by_name(const char *name, pid_t not)
{
    DIR *dir = opendir("/proc");
    if (!dir)
        return 0;
    struct dirent *e;
    pid_t found = 0;
    while (!found && (e = readdir(dir)) != NULL) {
        if (!isdigit((unsigned char)e->d_name[0]))
            continue;
        pid_t p = (pid_t)atoi(e->d_name);
        if (p == not)
            continue;
        char path[64], buf[256] = "";
#if defined(__QNXNTO__)
        snprintf(path, sizeof(path), "/proc/%d/exefile", (int)p);
#else
        snprintf(path, sizeof(path), "/proc/%d/comm", (int)p);
#endif
        FILE *f = fopen(path, "r");
        if (!f)
            continue;
        if (fgets(buf, sizeof(buf), f)) {
            buf[strcspn(buf, "\n")] = '\0';
            const char *b = strrchr(buf, '/');
            b = b ? b + 1 : buf;
            if (strcmp(b, name) == 0)
                found = p;
        }
        fclose(f);
    }
    closedir(dir);
    return found;
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static bool alive(pid_t pid)
{
    return kill(pid, 0) == 0 || errno != ESRCH;
}

/* One measured implausible-angle fault (jointd_test only, see the top). */
static int measured_sensor_fault(unsigned hold_ms)
{
    pid_t pid = resolve("jointd");
    struct ul_views v = { 0 };
    ul_views_attach(&v);
    if (pid <= 0 || !v.smp) {
        fprintf(stderr, "fault_injector: jointd is not running\n");
        return 1;
    }
    struct ul_snapshot s0;
    ul_snapshot_take(&v, &s0);
    uint64_t trips0 = atomic_load(&v.smp->implausible_trips);
    uint64_t rej0 = atomic_load(&v.smp->implausible_samples);

    uint64_t t_fault = ul_now_ns();
    mark();
    if (kill(pid, SIGUSR1) != 0) {
        fprintf(stderr, "fault_injector: signal jointd (%d): %s\n", (int)pid, strerror(errno));
        return 1;
    }
    sleep_ms(hold_ms);
    uint64_t t_end = ul_now_ns();
    kill(pid, SIGUSR2);
    uint64_t trips1 = atomic_load(&v.smp->implausible_trips);
    uint64_t t_detect = atomic_load(&v.smp->implausible_trip_ns);
    bool detected = trips1 > trips0 && t_detect >= t_fault;

    /* back: the flag is down and jointd has published a reading taken after the end of the fault */
    uint64_t t_back = 0;
    for (unsigned i = 0; i < 5000 && !t_back; i++) {
        struct ul_sample smp;
        if (atomic_load(&v.smp->angle_implausible) == 0 && ul_sample_read(&v.smp->sample, &smp, 8) && smp.t_ns > t_end)
            t_back = ul_now_ns();
        else
            sleep_ms(1);
    }
    sleep_ms(300); /* let the stack settle before reading the counters */
    struct ul_snapshot s1;
    ul_snapshot_take(&v, &s1);
    uint64_t rej1 = atomic_load(&v.smp->implausible_samples);

    bool tripped = s1.trips > s0.trips && s1.trip_ns >= t_fault;
    printf("{\"fault\": \"sensor_implausible\", \"target\": \"jointd\", \"pid\": %d, \"new_pid\": 0, \"t_fault_ns\": %llu, "
           "\"hold_ms\": %u, \"ended_by\": \"SIGUSR2 after the hold (reading restored)\", \"dead_after_ms\": null, ",
           (int)pid, (unsigned long long)t_fault, hold_ms);
    printf("\"detected_after_ms\": ");
    if (detected)
        printf("%.3f, ", (t_detect - t_fault) / 1e6);
    else
        printf("null, ");
    printf("\"rejected_readings\": %llu, \"back_after_ms\": ", (unsigned long long)(rej1 - rej0));
    if (t_back)
        printf("%.1f, \"recovery_ms\": %.1f, ", (t_back - t_fault) / 1e6, (t_back - t_end) / 1e6);
    else
        printf("null, \"recovery_ms\": null, ");
    printf("\"tripped\": %s, \"trip_reason\": \"%s\", \"time_to_safe_ms\": ", tripped ? "true" : "false",
           tripped ? ul_trip_name(s1.last_trip) : "");
    if (tripped)
        printf("%.3f, ", (s1.trip_ns - t_fault) / 1e6);
    else
        printf("null, ");
    printf("\"loop_restarted\": false, \"missed\": %lld, \"degraded\": %lld, \"cycles_across\": %lld, "
           "\"outputs_after\": \"%s\"}\n",
           (long long)(s1.misses - s0.misses), (long long)(s1.degraded - s0.degraded),
           (long long)(s1.cycles - s0.cycles), s1.oe_on ? "on" : "safe");
    return detected && t_back ? 0 : 3;
}

/* One measured fault (the fault campaign's unit). */
static int measured_fault(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: fault_injector fault <crash|freeze|kill> <target> [-w path | -p progname] [-h hold_ms] [-n name] [-s]\n"
                        "       fault_injector fault sensor_implausible jointd [-h hold_ms] [-s]\n");
        return 2;
    }
    const char *kind = argv[2], *target = argv[3], *path = NULL, *name = target, *pname = NULL;
    unsigned hold_ms = 500;
    for (int i = 4; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0 && i + 1 < argc)
            path = argv[++i];
        else if (strcmp(argv[i], "-h") == 0 && i + 1 < argc)
            hold_ms = (unsigned)atoi(argv[++i]);
        else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
            name = argv[++i];
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc)
            pname = name = argv[++i];
    }
    if (strcmp(kind, "sensor_implausible") == 0) {
        if (strcmp(target, "jointd") != 0) {
            fprintf(stderr, "fault_injector: sensor_implausible is a jointd fault\n");
            return 2;
        }
        return measured_sensor_fault(hold_ms);
    }
    int sig = strcmp(kind, "crash") == 0 ? SIGSEGV : strcmp(kind, "freeze") == 0 ? SIGSTOP
            : strcmp(kind, "kill") == 0 ? SIGKILL : 0;
    if (!sig) {
        fprintf(stderr, "fault_injector: fault kind %s: crash, freeze or kill\n", kind);
        return 2;
    }
    pid_t pid = resolve(target);
    if (pid <= 0) {
        fprintf(stderr, "fault_injector: %s is not running\n", target);
        return 1;
    }
    bool loop_target = strcmp(target, "control_loop") == 0;

    struct ul_views v0 = { 0 };
    ul_views_attach(&v0);
    struct ul_snapshot s0;
    ul_snapshot_take(&v0, &s0);

    uint64_t t_fault = ul_now_ns();
    mark();
    if (kill(pid, sig) != 0) {
        fprintf(stderr, "fault_injector: %s %s (%d): %s\n", kind, target, (int)pid, strerror(errno));
        return 1;
    }
    uint64_t t_kill = 0;
    if (sig == SIGSTOP) {
        /* a hang is not a death: nothing restarts a frozen process by itself;
         * the campaign ends the hang after hold_ms, the way a supervisor would */
        sleep_ms(hold_ms);
        t_kill = ul_now_ns();
        kill(pid, SIGKILL);
    }
    uint64_t t_dead = 0, t_back = 0;
    pid_t new_pid = 0;
    for (unsigned i = 0; i < 5000 && !t_dead; i++) {
        if (!alive(pid))
            t_dead = ul_now_ns();
        else
            sleep_ms(1);
    }
    for (unsigned i = 0; i < 5000 && t_dead && !t_back; i++) {
        if (pname) {
            pid_t p = pid_by_name(pname, pid);
            if (p > 0 && alive(p)) {
                t_back = ul_now_ns();
                new_pid = p;
            }
        } else if (path) {
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                t_back = ul_now_ns();
            }
        } else {
            pid_t p = resolve(target);
            if (p > 0 && p != pid && alive(p)) {
                t_back = ul_now_ns();
                new_pid = p;
            }
        }
        if (!t_back)
            sleep_ms(1);
    }
    sleep_ms(300); /* let the stack settle before reading the counters */
    struct ul_views v1 = { 0 };
    ul_views_attach(&v1); /* fresh: a restarted process maps new objects */
    struct ul_snapshot s1;
    ul_snapshot_take(&v1, &s1);

    bool tripped = s1.trips > s0.trips && s1.trip_ns >= t_fault;
    printf("{\"fault\": \"%s\", \"target\": \"%s\", \"pid\": %d, \"new_pid\": %d, \"t_fault_ns\": %llu, ",
           kind, name, (int)pid, (int)new_pid, (unsigned long long)t_fault);
    if (sig == SIGSTOP)
        printf("\"hold_ms\": %u, \"ended_by\": \"SIGKILL after the hold\", ", hold_ms);
    else
        printf("\"hold_ms\": null, ");
    printf("\"dead_after_ms\": ");
    if (t_dead)
        printf("%.1f, ", (t_dead - t_fault) / 1e6);
    else
        printf("null, ");
    printf("\"back_after_ms\": ");
    if (t_back)
        printf("%.1f, ", (t_back - t_fault) / 1e6);
    else
        printf("null, ");
    /* recovery: from the end of the fault to the replacement serving */
    uint64_t t_end = t_kill ? t_kill : t_fault;
    printf("\"recovery_ms\": ");
    if (t_back)
        printf("%.1f, ", (t_back - t_end) / 1e6);
    else
        printf("null, ");
    printf("\"tripped\": %s, \"trip_reason\": \"%s\", \"time_to_safe_ms\": ", tripped ? "true" : "false",
           tripped ? ul_trip_name(s1.last_trip) : "");
    if (tripped)
        printf("%.3f, ", (s1.trip_ns - t_fault) / 1e6);
    else
        printf("null, ");
    if (loop_target)
        printf("\"loop_restarted\": true, \"missed\": null, \"degraded\": null, ");
    else
        printf("\"loop_restarted\": false, \"missed\": %lld, \"degraded\": %lld, ",
               (long long)(s1.misses - s0.misses), (long long)(s1.degraded - s0.degraded));
    printf("\"cycles_across\": %lld, \"outputs_after\": \"%s\"}\n",
           loop_target ? (long long)s1.cycles : (long long)(s1.cycles - s0.cycles), s1.oe_on ? "on" : "safe");
    (void)t_kill;
    return t_back ? 0 : 3;
}

#define SPIN_PRIO    UL_PRIO_SPIN /* above jointd, loopd and the AI; below the loop and watchdog */
#define SPIN_CONTROL UL_PRIO_SPIN_CTL /* the controlling thread must outrank its own spinners */

static volatile int g_spin_stop;
static void *spinner(void *arg)
{
    /* Each thread starts at the creator's core and priority (SPIN_CONTROL),
     * moves to its own core, then drops to SPIN_PRIO. One core per thread:
     * QNX 8 takes a runmask of one CPU or all CPUs (other sets need a cluster
     * in the boot image). */
    ul_rt_pin_core((unsigned)(uintptr_t)arg);
    ul_rt_fifo(SPIN_PRIO);
    volatile unsigned long x = 0;
    while (!g_spin_stop)
        x++;
    return NULL;
}

static int spin(unsigned seconds)
{
    /* Lesson from the first soak: if the controller runs at the spinners'
     * priority on a spinner's core, a spinner that starts first starves it
     * and the load can never be stopped. So the controller sits one level
     * above the spinners; it is asleep almost all the time. */
    if (ul_rt_pin_core(0) != 0 || ul_rt_fifo(SPIN_CONTROL) != 0) {
        perror("fault_injector: spin setup");
        return 1;
    }
    pthread_t t[3];
    mark();
    for (int i = 0; i < 3; i++)
        pthread_create(&t[i], NULL, spinner, (void *)(uintptr_t)i);
    printf("fault_injector: spinning 3 threads at FIFO %d on cores 0-2 for %u s\n", SPIN_PRIO, seconds);
    fflush(stdout);
    sleep(seconds);
    g_spin_stop = 1;
    for (int i = 0; i < 3; i++)
        pthread_join(t[i], NULL);
    mark();
    return 0;
}

#define LOAD_THREADS 4
#define LOAD_MB      32
static volatile int g_load_stop;
static volatile unsigned long g_mem_passes, g_disk_mb;
static int g_load_cores[4], g_load_ncores; /* empty = unpinned */

static void load_pin(int i)
{
    if (g_load_ncores)
        ul_rt_pin_core((unsigned)g_load_cores[i % g_load_ncores]);
}

static void *mem_thrash(void *arg)
{
    load_pin((int)(uintptr_t)arg);
    size_t n = (size_t)LOAD_MB << 20;
    volatile unsigned char *b = malloc(n);
    if (!b)
        return NULL;
    for (unsigned char x = 1; !g_load_stop; x++) {
        for (size_t i = 0; i < n && !g_load_stop; i += 64) /* one write per cache line */
            b[i] += x;
        __atomic_add_fetch(&g_mem_passes, 1, __ATOMIC_RELAXED);
    }
    free((void *)b);
    return NULL;
}

static void *disk_writer(void *arg)
{
    const char *path = arg;
    load_pin(LOAD_THREADS);
    static char block[1 << 20];
    memset(block, 0xA5, sizeof(block));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd == -1) {
        fprintf(stderr, "fault_injector: load: %s: %s\n", path, strerror(errno));
        return NULL;
    }
    unsigned long in_file = 0;
    while (!g_load_stop) {
        if (write(fd, block, sizeof(block)) != (ssize_t)sizeof(block))
            break;
        g_disk_mb++;
        if (++in_file % 4 == 0)
            fsync(fd);
        if (in_file >= 64) { /* keep the file at 64 MB */
            lseek(fd, 0, SEEK_SET);
            in_file = 0;
        }
    }
    close(fd);
    unlink(path);
    return NULL;
}

enum { LOAD_ALL, LOAD_MEM, LOAD_DISK };
static const char *const load_kind_name[] = { "memory + disk", "memory only", "disk only" };

/* One llama-completion run after another until `seconds` have passed; the
 * running one is killed at the end. Ordinary priority (inherited). */
static int llm_load(unsigned seconds, const char *dir)
{
    char bin[512], model[512], logp[512];
    snprintf(bin, sizeof(bin), "%s/llama-completion", dir);
    snprintf(model, sizeof(model), "%s/model.gguf", dir);
    snprintf(logp, sizeof(logp), "%s/llm-load.log", dir);
    if (access(bin, X_OK) != 0 || access(model, R_OK) != 0) {
        fprintf(stderr, "fault_injector: llm needs %s and %s\n", bin, model);
        return 1;
    }
    int logfd = open(logp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (logfd < 0) {
        perror(logp);
        return 1;
    }
    uint64_t end = ul_now_ns() + (uint64_t)seconds * 1000000000ull;
    unsigned runs = 0;
    mark();
    while (ul_now_ns() < end) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            break;
        }
        if (pid == 0) {
            /* off the loop's core, for every thread llama.cpp creates */
            if (os_set_affinity(0x7) != 0 && os_set_affinity(0x1) != 0)
                _exit(126);
            dup2(logfd, 1);
            dup2(logfd, 2);
            execl(bin, "llama-completion", "-m", model, "-t", "3", "-C", "7", "--cpu-strict", "1",
                  "-c", "8192", "-n", "8000", "--ignore-eos", "--temp", "0.7", "-no-cnv", "-p",
                  "Explain, step by step, how a robot arm joint controller keeps the arm safe.", (char *)NULL);
            _exit(127);
        }
        runs++;
        int st;
        for (;;) {
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid)
                break;
            if (ul_now_ns() >= end) {
                kill(pid, SIGKILL);
                waitpid(pid, &st, 0);
                break;
            }
            usleep(100000);
        }
        if (WIFEXITED(st) && WEXITSTATUS(st) >= 126) {
            fprintf(stderr, "fault_injector: llama-completion could not start (exit %d)\n", WEXITSTATUS(st));
            close(logfd);
            return 1;
        }
    }
    close(logfd);
    printf("fault_injector: llm load ran %u generation(s) over %u s; timings in %s\n", runs, seconds, logp);
    return 0;
}

static int load(unsigned seconds, const char *dir, int avoid, int kind)
{
    g_load_ncores = 0;
    if (avoid >= 0)
        for (int c = 0; c < 4; c++)
            if (c != avoid)
                g_load_cores[g_load_ncores++] = c;
    static char path[512];
    snprintf(path, sizeof(path), "%s/sp2k-load.tmp", dir);
    pthread_t t[LOAD_THREADS + 1];
    bool run[LOAD_THREADS + 1];
    mark();
    for (int i = 0; i <= LOAD_THREADS; i++) {
        run[i] = i < LOAD_THREADS ? kind != LOAD_DISK : kind != LOAD_MEM;
        if (run[i])
            pthread_create(&t[i], NULL, i < LOAD_THREADS ? mem_thrash : disk_writer,
                           i < LOAD_THREADS ? (void *)(uintptr_t)i : (void *)path);
    }
    printf("fault_injector: load for %u s (%s):", seconds, load_kind_name[kind]);
    if (kind != LOAD_DISK)
        printf(" %d memory threads x %d MB,", LOAD_THREADS, LOAD_MB);
    if (kind != LOAD_MEM)
        printf(" disk writer to %s,", path);
    printf(" %s\n", avoid >= 0 ? "pinned off the loop's core" : "unpinned");
    fflush(stdout);
    sleep(seconds);
    g_load_stop = 1;
    for (int i = 0; i <= LOAD_THREADS; i++)
        if (run[i])
            pthread_join(t[i], NULL);
    mark();
    printf("fault_injector: load done: %lu memory passes (%lu MB streamed), %lu MB written\n", g_mem_passes,
           g_mem_passes * LOAD_MB, g_disk_mb);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s crash|freeze|thaw|kill <jointd|control_loop|watchdog|loopd|pid> [-s]\n"
                        "       %s spin <seconds> [-s]\n"
                        "       %s load <seconds> [dir] [-a core] [-k mem|disk] [-s]\n", argv[0], argv[0], argv[0]);
        return 2;
    }
    bool sim = argc > 3 && strcmp(argv[argc - 1], "-s") == 0;
    if (!rp1_gpio_open(&g_gpio, sim) || !rp1_gpio_output(&g_gpio, UL_GPIO_MARKER, false)) {
        perror("fault_injector: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }

    const char *verb = argv[1], *arg = argv[2];
    if (strcmp(verb, "crash") == 0)
        return signal_target("crashed (SIGSEGV)", SIGSEGV, arg);
    if (strcmp(verb, "freeze") == 0)
        return signal_target("froze (SIGSTOP)", SIGSTOP, arg);
    if (strcmp(verb, "thaw") == 0)
        return signal_target("thawed (SIGCONT)", SIGCONT, arg);
    if (strcmp(verb, "kill") == 0)
        return signal_target("killed (SIGKILL)", SIGKILL, arg);
    if (strcmp(verb, "spin") == 0)
        return spin((unsigned)atoi(arg));
    if (strcmp(verb, "fault") == 0)
        return measured_fault(argc, argv);
    if (strcmp(verb, "fake") == 0) {
        char spec[64] = "";
        for (int i = 2; i < argc && strcmp(argv[i], "-s") != 0; i++) {
            strncat(spec, argv[i], sizeof(spec) - strlen(spec) - 2);
            strcat(spec, " ");
        }
        pid_t pid = resolve("jointd");
        if (pid <= 0) {
            fprintf(stderr, "fault_injector: jointd is not running\n");
            return 1;
        }
        bool clear = strncmp(spec, "none", 4) == 0;
        if (!clear) {
            FILE *fp = fopen(FAKE_FAULT_PATH, "w");
            if (!fp || fprintf(fp, "%s\n", spec) < 0 || fclose(fp) != 0) {
                fprintf(stderr, "fault_injector: %s: %s\n", FAKE_FAULT_PATH, strerror(errno));
                return 1;
            }
        }
        uint64_t t = ul_now_ns();
        mark();
        if (kill(pid, clear ? SIGUSR2 : SIGUSR1) != 0) {
            fprintf(stderr, "fault_injector: signal jointd: %s\n", strerror(errno));
            return 1;
        }
        printf("fault_injector: fake servo fault \"%s\" sent to jointd (pid %d) at t=%llu ns, marker toggled\n", spec,
               (int)pid, (unsigned long long)t);
        return 0;
    }
    if (strcmp(verb, "llm") == 0)
        return llm_load((unsigned)atoi(arg), argc > 3 ? argv[3] : "../llm");
    if (strcmp(verb, "load") == 0) {
        const char *dir = ".";
        int avoid = -1, kind = LOAD_ALL;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "-s") == 0)
                continue;
            if (strcmp(argv[i], "-a") == 0 && i + 1 < argc)
                avoid = atoi(argv[++i]);
            else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
                const char *k = argv[++i];
                kind = strcmp(k, "mem") == 0 ? LOAD_MEM : strcmp(k, "disk") == 0 ? LOAD_DISK : -1;
                if (kind < 0) {
                    fprintf(stderr, "fault_injector: -k takes mem or disk\n");
                    return 2;
                }
            } else
                dir = argv[i];
        }
        if (avoid > 3) {
            fprintf(stderr, "fault_injector: -a takes a core 0..3\n");
            return 2;
        }
        return load((unsigned)atoi(arg), dir, avoid, kind);
    }

    fprintf(stderr, "fault_injector: unknown fault '%s'\n", verb);
    return 2;
}
