/* Linux (PREEMPT_RT) side of the OS layer (see os.h). */
#include "os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Abstract-namespace address "\0sp2k/<name>": no file to clean up after a crash. */
static socklen_t sp2k_addr(struct sockaddr_un *a, const char *name)
{
    memset(a, 0, sizeof(*a));
    a->sun_family = AF_UNIX;
    int n = snprintf(a->sun_path + 1, sizeof(a->sun_path) - 1, "sp2k/%s", name);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n);
}

/* ---- tick: absolute sleeps on CLOCK_MONOTONIC, the standard RT-Linux pattern ---- */

int os_tick_start(struct os_tick *t, uint64_t first_ns, uint64_t period_ns, int prio)
{
    (void)prio; /* the sleeping thread's own SCHED_FIFO priority applies */
    memset(t, 0, sizeof(*t));
    t->period_ns = period_ns;
    t->next_ns = first_ns ? first_ns : now_ns() + period_ns;
    return 0;
}

int os_tick_wait(struct os_tick *t)
{
    struct timespec ts = { (time_t)(t->next_ns / 1000000000ull), (long)(t->next_ns % 1000000000ull) };
    int rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    if (rc != 0) {
        errno = rc;
        return -1; /* EINTR: the same tick is waited for again next call */
    }
    t->next_ns += t->period_ns;
    return 0;
}

unsigned os_tick_drain(struct os_tick *t)
{
    unsigned n = 0;
    uint64_t now = now_ns();
    while (t->next_ns <= now) {
        t->next_ns += t->period_ns;
        n++;
    }
    return n;
}

void os_tick_stop(struct os_tick *t) { (void)t; }

/* ---- events: Unix datagram socket ---- */

struct wire_event {
    int32_t code, value;
};

int os_chan_open(struct os_chan *c, const char *name)
{
    c->att = NULL;
    c->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (c->fd == -1)
        return -1;
    struct sockaddr_un a;
    socklen_t len = sp2k_addr(&a, name);
    if (bind(c->fd, (struct sockaddr *)&a, len) != 0) {
        close(c->fd);
        c->fd = -1;
        return -1;
    }
    return 0;
}

int os_chan_recv(struct os_chan *c, uint64_t timeout_ns, struct os_event *ev)
{
    struct pollfd p = { c->fd, POLLIN, 0 };
    struct timespec to = { (time_t)(timeout_ns / 1000000000ull), (long)(timeout_ns % 1000000000ull) };
    int r = ppoll(&p, 1, &to, NULL);
    if (r == 0)
        return OS_RECV_TIMEOUT;
    if (r < 0)
        return OS_RECV_OTHER; /* EINTR */
    struct wire_event w;
    ssize_t n = recv(c->fd, &w, sizeof(w), MSG_DONTWAIT);
    if (n != (ssize_t)sizeof(w))
        return OS_RECV_OTHER;
    ev->code = w.code;
    ev->value = w.value;
    return OS_RECV_EVENT;
}

int os_link_open(struct os_link *l, const char *name)
{
    l->name = name;
    l->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (l->fd == -1)
        return -1;
    struct sockaddr_un a;
    socklen_t len = sp2k_addr(&a, name);
    if (connect(l->fd, (struct sockaddr *)&a, len) != 0) {
        close(l->fd);
        l->fd = -1;
        return -1;
    }
    return 0;
}

int os_link_send(struct os_link *l, int code, int value)
{
    if (l->fd == -1) {
        errno = ENOTCONN;
        return -1;
    }
    struct wire_event w = { code, value };
    return send(l->fd, &w, sizeof(w), MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)sizeof(w) ? 0 : -1;
}

void os_link_close(struct os_link *l)
{
    if (l->fd != -1)
        close(l->fd);
    l->fd = -1;
}

/* ---- affinity ---- */

int os_set_affinity(unsigned mask)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    for (unsigned i = 0; i < 32; i++)
        if (mask & (1u << i))
            CPU_SET(i, &set);
    return sched_setaffinity(0, sizeof(set), &set); /* 0 = this thread; new threads inherit */
}

int os_get_affinity(unsigned *mask)
{
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof(set), &set) != 0)
        return -1;
    *mask = 0;
    for (unsigned i = 0; i < 32; i++)
        if (CPU_ISSET(i, &set))
            *mask |= 1u << i;
    return 0;
}

/* ---- RP1 ---- */

/* /dev/gpiomem0 on the Pi 5 kernel maps RP1's GPIO area: IO_BANK0 at offset 0,
 * SYS_RIO0 at 0x10000, PADS_BANK0 at 0x20000 (0x30000 bytes). It needs no
 * root, only the gpio group. The driver only accepts a mapping that starts at
 * offset 0 and covers the whole window (6.18.66-rt, 16 KB pages: any smaller
 * or offset mapping fails with EINVAL), so the window is mapped once and the
 * caller gets a pointer into it. Anything else, or a failure, uses /dev/mem. */
#define RP1_GPIOMEM_BASE 0x1f000d0000ull
#define RP1_GPIOMEM_LEN  0x30000ull

static volatile uint8_t *gpiomem_window;

static volatile uint32_t *map_dev(const char *dev, off_t off, size_t len)
{
    int fd = open(dev, O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd == -1)
        return NULL;
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off);
    close(fd);
    return p == MAP_FAILED ? NULL : (volatile uint32_t *)p;
}

volatile uint32_t *os_map_rp1(uint64_t phys, size_t len)
{
    if (phys >= RP1_GPIOMEM_BASE && phys + len <= RP1_GPIOMEM_BASE + RP1_GPIOMEM_LEN &&
        access("/dev/gpiomem0", R_OK | W_OK) == 0) {
        if (!gpiomem_window)
            gpiomem_window = (volatile uint8_t *)map_dev("/dev/gpiomem0", 0, RP1_GPIOMEM_LEN);
        if (gpiomem_window)
            return (volatile uint32_t *)(gpiomem_window + (phys - RP1_GPIOMEM_BASE));
    }
    return map_dev("/dev/mem", (off_t)phys, len);
}

/* ---- loopd client: one request per connection on "sp2k/loopd" ----
 * Request:  "<node>\n" or "<node> <text>\n"
 * Reply:    "<errno> <text>"   (errno 0 = ok) */

int os_loopd_call(const char *node, const char *write_text, char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd == -1)
        return errno;
    struct sockaddr_un a;
    socklen_t alen = sp2k_addr(&a, OS_LOOPD_NAME);
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&a, alen) != 0) {
        int e = errno;
        close(fd);
        return e == ECONNREFUSED ? EHOSTDOWN : e;
    }
    char req[160];
    int n = write_text ? snprintf(req, sizeof(req), "%s %s\n", node, write_text) : snprintf(req, sizeof(req), "%s\n", node);
    if (n < 0 || (size_t)n >= sizeof(req) || send(fd, req, (size_t)n, MSG_NOSIGNAL) != n) {
        close(fd);
        return EIO;
    }
    shutdown(fd, SHUT_WR);
    char reply[1200];
    size_t got = 0;
    for (;;) {
        ssize_t r = recv(fd, reply + got, sizeof(reply) - 1 - got, 0);
        if (r <= 0)
            break;
        got += (size_t)r;
        if (got == sizeof(reply) - 1)
            break;
    }
    close(fd);
    reply[got] = '\0';
    char *rest;
    long e = strtol(reply, &rest, 10);
    if (rest == reply)
        return EPROTO;
    if (*rest == ' ')
        rest++;
    if (size)
        snprintf(out, size, "%s", rest);
    return (int)e;
}

/* ---- sandbox ---- */

#include <grp.h>
#include <stdarg.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>

/* No new processes, but threads (the language model runs worker threads).
 * RLIMIT_NPROC cannot do this on Linux: threads count against it too, so a
 * limit of 0 stopped llama.cpp creating its workers. A seccomp filter lets
 * clone through only with CLONE_THREAD (a thread of this process; the kernel
 * requires CLONE_VM with it), refuses fork and vfork with EPERM, and answers
 * clone3 with ENOSYS so the C library falls back to clone for threads (clone3
 * passes its flags in memory, which a filter cannot read). */
static int no_fork_filter(void)
{
#if defined(__aarch64__)
#define SP_AUDIT_ARCH AUDIT_ARCH_AARCH64
#elif defined(__x86_64__)
#define SP_AUDIT_ARCH AUDIT_ARCH_X86_64
#else
    return ENOSYS;
#endif
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SP_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#ifdef __NR_clone3
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone3, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
#endif
#ifdef __NR_fork
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_fork, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
#endif
#ifdef __NR_vfork
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_vfork, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
#endif
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        /* clone's flags: the first argument, low 32 bits (little-endian) */
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
    };
    struct sock_fprog prog = { (unsigned short)(sizeof(f) / sizeof(f[0])), f };
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) == 0 ? 0 : errno;
}


static void rep(char **p, size_t *left, const char *fmt, ...)
{
    if (*left < 2)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(*p, *left, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((size_t)n >= *left)
        n = (int)*left - 1;
    *p += n;
    *left -= (size_t)n;
}

static int write_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd == -1)
        return errno;
    ssize_t n = write(fd, text, strlen(text));
    int e = n < 0 ? errno : 0;
    close(fd);
    return e;
}

int os_sandbox_self(const struct os_sandbox *sb, char *report, size_t size)
{
    char *p = report;
    size_t left = size;
    int first_err = 0;
#define FAILED(what, e) do { rep(&p, &left, "FAIL %s: %s\n", what, strerror(e)); if (!first_err) first_err = e; } while (0)
    if (size)
        report[0] = '\0';

    if (os_set_affinity(sb->cpu_mask) == 0)
        rep(&p, &left, "ok cores: affinity mask 0x%x\n", sb->cpu_mask);
    else
        FAILED("cores", errno);

    /* CPU budget: a cgroup v2 group of its own with cpu.max */
    char SANDBOX_CGROUP[128], path[192];
    snprintf(SANDBOX_CGROUP, sizeof(SANDBOX_CGROUP), "/sys/fs/cgroup/sp2k-%s", sb->name ? sb->name : "advisor");
#define CG(file) (snprintf(path, sizeof(path), "%s/%s", SANDBOX_CGROUP, file), path)
    char buf[64];
    int e = 0;
    if (mkdir(SANDBOX_CGROUP, 0755) != 0 && errno != EEXIST)
        e = errno;
    if (!e && access(CG("cpu.max"), W_OK) != 0)
        write_file("/sys/fs/cgroup/cgroup.subtree_control", "+cpu"); /* enable the cpu controller below the root */
    if (sb->budget_ns)
        snprintf(buf, sizeof(buf), "%llu %llu\n", (unsigned long long)(sb->budget_ns / 1000),
                 (unsigned long long)(sb->period_ns / 1000));
    else
        snprintf(buf, sizeof(buf), "max\n");
    if (!e)
        e = write_file(CG("cpu.max"), buf);
    if (!e) {
        char pid[24];
        snprintf(pid, sizeof(pid), "%d\n", (int)getpid());
        e = write_file(CG("cgroup.procs"), pid);
    }
    if (!e)
        rep(&p, &left, "ok cpu-budget: cgroup v2 %s cpu.max %s", SANDBOX_CGROUP, buf); /* buf: the cpu.max line */
    else
        FAILED("cpu-budget", e);
    /* cores, enforced: the cgroup's cpuset, which the process cannot widen */
    char cpus[32] = "";
    for (unsigned c = 0; c < 32; c++)
        if (sb->cpu_mask & (1u << c)) {
            size_t n = strlen(cpus);
            snprintf(cpus + n, sizeof(cpus) - n, "%s%u", n ? "," : "", c);
        }
    strcat(cpus, "\n");
    if (access(CG("cpuset.cpus"), W_OK) != 0)
        write_file("/sys/fs/cgroup/cgroup.subtree_control", "+cpuset");
    e = write_file(CG("cpuset.cpus"), cpus);
    if (!e)
        rep(&p, &left, "ok cores-enforced: cgroup cpuset.cpus %.*s\n", (int)strcspn(cpus, "\n"), cpus);
    else
        FAILED("cores-enforced", e);
    if (setpriority(PRIO_PROCESS, 0, 10) == 0)
        rep(&p, &left, "ok scheduling: SCHED_OTHER nice 10 (no real-time priority)\n");
    else
        FAILED("scheduling", errno);

    struct rlimit rl = { (rlim_t)sb->mem_bytes, (rlim_t)sb->mem_bytes };
    if (setrlimit(RLIMIT_AS, &rl) == 0)
        rep(&p, &left, "ok memory: RLIMIT_AS %llu MB\n", (unsigned long long)(sb->mem_bytes >> 20));
    else
        FAILED("memory", errno);

    int dropped = 0;
    for (int cap = 0; cap < 64; cap++) {
        if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) == 0)
            dropped++;
        else if (errno == EINVAL)
            break;
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0)
        rep(&p, &left, "ok privileges: capability bounding set emptied (%d dropped), no_new_privs\n", dropped);
    else
        FAILED("privileges", errno);

    gid_t g = (gid_t)sb->gid;
    if (setgroups(1, &g) == 0 && setgid(g) == 0 && setuid((uid_t)sb->uid) == 0)
        rep(&p, &left, "ok identity: uid %u gid %u, groups { %u }\n", sb->uid, sb->gid, sb->gid);
    else
        FAILED("identity", errno);

    /* check: no effective capability left */
    FILE *f = fopen("/proc/self/status", "r");
    char line[128];
    while (f && fgets(line, sizeof(line), f))
        if (strncmp(line, "CapEff:", 7) == 0) {
            line[strcspn(line, "\n")] = '\0';
            unsigned long long cap = strtoull(line + 7, NULL, 16);
            if (cap == 0)
                rep(&p, &left, "ok capabilities: CapEff 0\n");
            else
                FAILED("capabilities", EPERM);
        }
    if (f)
        fclose(f);
    /* no new processes, threads allowed (after no_new_privs, so no privilege needed) */
    e = no_fork_filter();
    if (!e)
        rep(&p, &left, "ok processes: seccomp, clone only for threads (fork, vfork, new processes: EPERM)\n");
    else
        FAILED("processes", e);
#undef FAILED
    return first_err;
}

int os_probe_claim_name(const char *name)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd == -1)
        return errno;
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    int n = snprintf(a.sun_path + 1, sizeof(a.sun_path) - 1, "sp2k/%s", name);
    socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n);
    int e = bind(fd, (struct sockaddr *)&a, alen) == 0 ? 0 : errno;
    close(fd);
    return e;
}
