/* QNX side of the OS layer (see os.h). This is the code the stack ran before
 * the layer existed, moved here unchanged. */
#include "os.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <grp.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/resource.h>
#include <unistd.h>

#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)

static struct timespec ts_of(uint64_t ns)
{
    return (struct timespec){ (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
}

/* ---- tick ---- */

int os_tick_start(struct os_tick *t, uint64_t first_ns, uint64_t period_ns, int prio)
{
    memset(t, 0, sizeof(*t));
    t->period_ns = period_ns;
    t->chid = ChannelCreate(_NTO_CHF_PRIVATE | (prio < 0 ? _NTO_CHF_FIXED_PRIORITY : 0));
    if (t->chid == -1)
        return -1;
    if (prio < 0)
        prio = 1; /* ignored by a fixed-priority channel */
    t->coid = ConnectAttach(0, 0, t->chid, _NTO_SIDE_CHANNEL, 0);
    if (t->coid == -1)
        return -1;
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, t->coid, prio, PULSE_TICK, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &t->tid) != 0)
        return -1;
    t->timer = true;
    struct itimerspec its = { .it_value = ts_of(first_ns ? first_ns : period_ns), .it_interval = ts_of(period_ns) };
    return timer_settime(t->tid, first_ns ? TIMER_ABSTIME : 0, &its, NULL) == 0 ? 0 : -1;
}

int os_tick_wait(struct os_tick *t)
{
    struct _pulse p;
    for (;;) {
        if (MsgReceivePulse(t->chid, &p, sizeof(p), NULL) == -1)
            return -1; /* EINTR */
        if (p.code == PULSE_TICK)
            return 0;
    }
}

unsigned os_tick_drain(struct os_tick *t)
{
    unsigned n = 0;
    struct _pulse p;
    for (;;) {
        uint64_t zero = 0;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &zero, NULL);
        if (MsgReceivePulse(t->chid, &p, sizeof(p), NULL) == -1)
            return n;
        if (p.code == PULSE_TICK)
            n++;
    }
}

void os_tick_stop(struct os_tick *t)
{
    if (t->timer)
        timer_delete(t->tid);
    t->timer = false;
}

/* ---- events ---- */

int os_chan_open(struct os_chan *c, const char *name)
{
    c->fd = -1;
    c->att = name_attach(NULL, name, 0);
    return c->att ? 0 : -1;
}

int os_chan_recv(struct os_chan *c, uint64_t timeout_ns, struct os_event *ev)
{
    name_attach_t *att = c->att;
    union {
        struct _pulse pulse;
        struct _io_connect connect;
        uint16_t type;
        char raw[512];
    } msg;
    uint64_t to = timeout_ns;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &to, NULL);
    int rcvid = MsgReceive(att->chid, &msg, sizeof(msg), NULL);
    if (rcvid == -1)
        return errno == ETIMEDOUT ? OS_RECV_TIMEOUT : OS_RECV_OTHER;
    if (rcvid == 0) {
        if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
            ConnectDetach(msg.pulse.scoid);
            return OS_RECV_OTHER;
        }
        if (msg.pulse.code < 0)
            return OS_RECV_OTHER; /* other kernel pulses */
        ev->code = msg.pulse.code;
        ev->value = msg.pulse.value.sival_int;
        return OS_RECV_EVENT;
    }
    /* name_open() sends an _IO_CONNECT; accept it, refuse anything else. */
    if (msg.type == _IO_CONNECT)
        MsgReply(rcvid, EOK, NULL, 0);
    else
        MsgError(rcvid, ENOSYS);
    return OS_RECV_OTHER;
}

int os_link_open(struct os_link *l, const char *name)
{
    l->name = name;
    l->fd = name_open(name, 0);
    return l->fd == -1 ? -1 : 0;
}

int os_link_send(struct os_link *l, int code, int value)
{
    if (l->fd == -1) {
        errno = ENOTCONN;
        return -1;
    }
    return MsgSendPulse(l->fd, -1, code, value) == -1 ? -1 : 0;
}

void os_link_close(struct os_link *l)
{
    if (l->fd != -1)
        name_close(l->fd);
    l->fd = -1;
}

/* ---- affinity ---- */

int os_set_affinity(unsigned mask)
{
    /* Runmask and inherit mask (4 CPUs on the Pi 5, so one word each). QNX 8
     * accepts one CPU, all CPUs, or a cluster defined in the boot image. */
    struct {
        int size;
        unsigned runmask[1];
        unsigned inherit[1];
    } m = { 1, { mask }, { mask } };
    return ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT, &m) == -1 ? -1 : 0;
}

int os_get_affinity(unsigned *mask)
{
    /* zero masks: nothing is changed, the current ones are returned */
    struct {
        int size;
        unsigned runmask[1];
        unsigned inherit[1];
    } m = { 1, { 0 }, { 0 } };
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT, &m) == -1)
        return -1;
    *mask = m.runmask[0];
    return 0;
}

/* ---- RP1 ---- */

volatile uint32_t *os_map_rp1(uint64_t phys, size_t len)
{
    void *p = mmap_device_memory(NULL, len, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, phys);
    return p == MAP_FAILED ? NULL : (volatile uint32_t *)p;
}

/* ---- loopd client: the nodes are files under /dev/loop ---- */

int os_loopd_call(const char *node, const char *write_text, char *out, size_t size)
{
    char path[64];
    snprintf(path, sizeof(path), "/dev/loop/%s", node);
    int fd = open(path, write_text ? O_WRONLY : O_RDONLY);
    if (fd == -1)
        return errno;
    int rc = 0;
    if (size)
        out[0] = '\0';
    if (write_text) {
        if (write(fd, write_text, strlen(write_text)) < 0)
            rc = errno;
    } else {
        ssize_t n = read(fd, out, size ? size - 1 : 0);
        if (n < 0)
            rc = errno;
        else if (size)
            out[n] = '\0';
    }
    close(fd);
    return rc;
}

/* ---- sandbox ---- */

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

static void ns_to_ts(uint64_t ns, struct timespec *ts)
{
    ts->tv_sec = (time_t)(ns / 1000000000ull);
    ts->tv_nsec = (long)(ns % 1000000000ull);
}

int os_sandbox_self(const struct os_sandbox *sb, char *report, size_t size)
{
    char *p = report;
    size_t left = size;
    int first_err = 0;
#define FAILED(what, e) do { rep(&p, &left, "FAIL %s: %s\n", what, strerror(e)); if (!first_err) first_err = e; } while (0)
    if (size)
        report[0] = '\0';

    /* cores: QNX 8 takes one CPU or all, so the lowest core of the mask */
    unsigned core = 0;
    while (core < 31 && !(sb->cpu_mask & (1u << core)))
        core++;
    if (os_set_affinity(1u << core) == 0)
        rep(&p, &left, "ok cores: runmask 0x%x (core %u; QNX 8 takes one core or all)\n", 1u << core, core);
    else
        FAILED("cores", errno);

    /* CPU budget: SCHED_SPORADIC */
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = sb->prio;
    sp.sched_ss_low_priority = sb->low_prio;
    ns_to_ts(sb->budget_ns, &sp.sched_ss_init_budget);
    ns_to_ts(sb->period_ns, &sp.sched_ss_repl_period);
    sp.sched_ss_max_repl = 10;
    int rc;
    if (sb->budget_ns == 0) {
        rc = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
        if (rc == 0)
            rep(&p, &left, "ok cpu-budget: none asked; SCHED_RR priority %d\n", sb->prio);
        else
            FAILED("cpu-budget", rc);
    } else if ((rc = pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp)) == 0)
        rep(&p, &left, "ok cpu-budget: SCHED_SPORADIC priority %d for %llu us per %llu us, then priority %d\n",
            sb->prio, (unsigned long long)(sb->budget_ns / 1000), (unsigned long long)(sb->period_ns / 1000),
            sb->low_prio);
    else
        FAILED("cpu-budget", rc);

    struct rlimit rl = { (rlim_t)sb->mem_bytes, (rlim_t)sb->mem_bytes };
    if (setrlimit(RLIMIT_AS, &rl) == 0)
        rep(&p, &left, "ok memory: RLIMIT_AS %llu MB\n", (unsigned long long)(sb->mem_bytes >> 20));
    else
        FAILED("memory", errno);

    /* priority: non-root may use 1..prio only. An allowed subrange of
     * PROCMGR_AID_PRIORITY replaces the non-root ceiling (63), so the runaway
     * can no longer reach 63. Set while still root: a non-root process may not
     * set it (EPERM, measured on QNX 8.0), nor widen it. Root: denied. Both locked. */
    int pr = procmgr_ability(0, PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_SUBRANGE | PROCMGR_AOP_LOCK |
                                    PROCMGR_AID_PRIORITY, (uint64_t)1, (uint64_t)sb->prio,
                             PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PRIORITY, PROCMGR_AID_EOL);
    if (pr == EOK)
        rep(&p, &left, "ok priority: 1-%d only once non-root (PROCMGR_AID_PRIORITY subrange, locked; the loop runs at 80)\n",
            sb->prio);
    else
        FAILED("priority", pr);

    gid_t g = (gid_t)sb->gid;
    if (setgroups(1, &g) == 0 && setgid(g) == 0 && setuid((uid_t)sb->uid) == 0)
        rep(&p, &left, "ok identity: uid %u gid %u, groups { %u }\n", sb->uid, sb->gid, sb->gid);
    else
        FAILED("identity", errno);

    /* abilities (priority: above): denied for root and non-root alike, and locked so they
     * cannot be granted back (by this process or anything it could start) */
    const unsigned op = PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK;
    /* procmgr_ability returns EOK or an errno value */
    int ar = procmgr_ability(0, op | PROCMGR_AID_MEM_PHYS, op | PROCMGR_AID_MEM_ADD, op | PROCMGR_AID_MEM_SPECIAL,
                        op | PROCMGR_AID_MEM_GLOBAL, op | PROCMGR_AID_MEM_PEER, op | PROCMGR_AID_MEM_LOCK,
                        op | PROCMGR_AID_IO, op | PROCMGR_AID_INTERRUPT,
                        op | PROCMGR_AID_SCHEDULE, op | PROCMGR_AID_RUNSTATE, op | PROCMGR_AID_CPUMODE,
                        op | PROCMGR_AID_PATHSPACE, op | PROCMGR_AID_PUBLIC_CHANNEL, op | PROCMGR_AID_SPAWN,
                        op | PROCMGR_AID_FORK, op | PROCMGR_AID_SPAWN_SETUID, op | PROCMGR_AID_SPAWN_SETGID,
                        op | PROCMGR_AID_SETUID, op | PROCMGR_AID_SETGID, op | PROCMGR_AID_RLIMIT,
                        op | PROCMGR_AID_RLIMIT_PEER, op | PROCMGR_AID_TRACE, op | PROCMGR_AID_SIGNAL,
                        op | PROCMGR_AID_XPROCESS_QUERY, op | PROCMGR_AID_XPROCESS_DEBUG,
                        op | PROCMGR_AID_XPROCESS_MEM_READ, op | PROCMGR_AID_REBOOT, op | PROCMGR_AID_CLOCKSET,
                        op | PROCMGR_AID_CONFSET, op | PROCMGR_AID_RSRCDBMGR, op | PROCMGR_AID_PROT_WRITE_AND_EXEC,
                        op | PROCMGR_AID_MAP_FIXED, op | PROCMGR_AID_CHROOT, op | PROCMGR_AID_POWER,
                        PROCMGR_AID_EOL);
    if (ar == EOK)
        rep(&p, &left, "ok abilities: denied and locked: mem_phys mem_add mem_special mem_global mem_peer mem_lock io "
                       "interrupt schedule runstate cpumode pathspace public_channel spawn fork spawn_setuid "
                       "spawn_setgid setuid setgid rlimit rlimit_peer trace signal xprocess_query xprocess_debug "
                       "xprocess_mem_read reboot clockset confset rsrcdbmgr prot_write_and_exec map_fixed chroot "
                       "power\n");
    else
        FAILED("abilities", ar);
#undef FAILED
    return first_err;
}

int os_probe_claim_name(const char *name)
{
    name_attach_t *a = name_attach(NULL, name, 0);
    if (!a)
        return errno;
    name_detach(a, 0);
    return 0;
}
