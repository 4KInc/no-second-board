/*
 * The thin OS layer: everything the stack needs from the kernel that QNX and
 * Linux spell differently. The loop logic, shared memory, seqlocks and the
 * watchdog's latch rules sit above this line and are the same on both.
 *
 * Each side uses its own natural real-time primitive, so the comparison is
 * QNX at its best against Linux PREEMPT_RT at its best:
 *
 *                  QNX (os_qnx.c)                      Linux (os_linux.c)
 *   tick           timer -> pulse on a private channel  clock_nanosleep(TIMER_ABSTIME)
 *   events         name_attach channel, MsgSendPulse    Unix datagram socket, MSG_DONTWAIT
 *   affinity       ThreadCtl runmask (+ inherit)        sched_setaffinity
 *   RP1 registers  mmap_device_memory                   /dev/gpiomem0 (or /dev/mem)
 *   loopd          /dev/loop/... resource manager         Unix stream socket (loopctl)
 *   sandbox        SCHED_SPORADIC budget, procmgr         cgroup v2 cpu.max budget, capability
 *                  abilities denied and locked, uid drop  bounding set dropped, no_new_privs, uid drop
 *   I2C            i2c_bus_qnx.c: devctlv to a          i2c_bus_linux.c: I2C_RDWR into
 *                  user-space driver process            the kernel's driver
 */
#ifndef OS_H
#define OS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#if defined(__QNXNTO__)
#define OS_NAME            "QNX"
#define OS_I2C_DEFAULT_BUS "/dev/i2c1"
#else
#define OS_NAME            "Linux"
#define OS_I2C_DEFAULT_BUS "/dev/i2c-1"
#endif

/* ---- periodic tick ---------------------------------------------------- */

struct os_tick {
    uint64_t period_ns;
    uint64_t next_ns; /* Linux: next absolute wake-up */
    int chid, coid;   /* QNX: private channel the timer pulses */
    timer_t tid;
    bool timer;
};

/* Start ticking every period_ns. first_ns: absolute CLOCK_MONOTONIC time of the
 * first tick, or 0 for one period from now. `prio` is the QNX pulse priority
 * (unused on Linux, where the waiting thread's own priority applies); prio < 0:
 * the waiting thread keeps its own priority (QNX: a fixed-priority channel, so
 * a pulse never lifts it; used for the sandboxed advisor). */
int os_tick_start(struct os_tick *t, uint64_t first_ns, uint64_t period_ns, int prio);
/* Block until the next tick. 0 = ticked, -1 = interrupted by a signal.
 * A tick that is already due (the caller overran) returns at once. */
int os_tick_wait(struct os_tick *t);
/* Discard ticks that are already due (after a stall). Returns how many. */
unsigned os_tick_drain(struct os_tick *t);
void os_tick_stop(struct os_tick *t);

/* ---- events: small one-way messages to a named receiver ---------------- */
/* Used for the loop's heartbeat and loopd's arm request to the watchdog.
 * Sending never blocks: a full or missing receiver is an error the sender counts. */

struct os_event {
    int code;
    int value;
};

enum { OS_RECV_TIMEOUT = 0, OS_RECV_EVENT = 1, OS_RECV_OTHER = 2 };

struct os_chan {
    void *att; /* QNX name_attach_t */
    int fd;    /* Linux socket */
};
struct os_link {
    const char *name;
    int fd; /* QNX coid / Linux socket, -1 when closed */
};

int os_chan_open(struct os_chan *c, const char *name);
/* Wait up to timeout_ns. OS_RECV_EVENT fills *ev; OS_RECV_TIMEOUT means nothing
 * arrived in time; OS_RECV_OTHER means woken by something else (connection
 * bookkeeping, a signal): not an event and not a timeout. */
int os_chan_recv(struct os_chan *c, uint64_t timeout_ns, struct os_event *ev);

/* Connect to a receiver (may block briefly: init time only). 0 or -1. */
int os_link_open(struct os_link *l, const char *name);
/* Non-blocking send. 0 or -1 (receiver gone, queue full). Safe inside the loop. */
int os_link_send(struct os_link *l, int code, int value);
void os_link_close(struct os_link *l);

/* ---- CPU affinity ------------------------------------------------------ */
/* Restrict the calling thread, and threads it creates later, to the CPUs in `mask`. */
int os_set_affinity(unsigned mask);
/* The calling thread's current CPU mask (to put it back after moving it). 0 on success. */
int os_get_affinity(unsigned *mask);

/* ---- RP1 registers (Pi 5) ---------------------------------------------- */
/* Map `len` bytes of RP1 registers at CPU physical address `phys`, uncached. NULL on error. */
volatile uint32_t *os_map_rp1(uint64_t phys, size_t len);

/* ---- loopd client (used by loopctl) ------------------------------------ */
/* Read (`write_text` NULL) or write one of loopd's nodes: status, setpoint, arm.
 * On success the reply text goes to `out`. Returns 0 or an errno value. */
int os_loopd_call(const char *node, const char *write_text, char *out, size_t size);

/* ---- sandbox for an untrusted helper (the AI advisor) ------------------ */
/* Called once by the process itself, as root, before it does anything else.
 * Each kernel applies its own native mechanisms (os_qnx.c / os_linux.c):
 *   CPU budget  QNX: SCHED_SPORADIC (prio for budget_ns per period_ns, then
 *               low_prio).  Linux: cgroup v2 cpu.max (budget per period) in
 *               /sys/fs/cgroup/sp2k-<name>, SCHED_OTHER nice 10 (prio and
 *               low_prio unused). budget_ns = 0: no budget (QNX: SCHED_RR at
 *               prio; Linux: cpu.max "max").
 *   cores       cpu_mask (QNX 8 accepts one core or all: the lowest core in the
 *               mask is used and reported).
 *   memory      RLIMIT_AS = mem_bytes.
 *   identity    supplementary groups = { gid }, gid, uid; no way back.
 *   privileges  QNX: procmgr abilities denied and locked for root and non-root
 *               (physical memory, I/O, interrupts, priority, scheduling others,
 *               path space, fork/spawn, setuid, rlimit, tracing, ...).
 *               Linux: capability bounding set emptied, no_new_privs, all
 *               capabilities gone with the uid change; new processes
 *               refused by a seccomp filter (clone only with CLONE_THREAD;
 *               fork/vfork EPERM), threads still allowed.
 * One report line per measure: "ok <what>: <detail>" / "FAIL <what>: <error>"
 * / "info <what>: <detail>". Returns 0 if every measure applied. */
struct os_sandbox {
    const char *name;           /* Linux cgroup sp2k-<name>; NULL = "advisor" */
    unsigned uid, gid;
    unsigned cpu_mask;
    int prio, low_prio;
    uint64_t budget_ns, period_ns;
    uint64_t mem_bytes;
};
int os_sandbox_self(const struct os_sandbox *sb, char *report, size_t size);

/* Containment test hook: try to register `name` as a service the way the
 * stack's own processes do (QNX name_attach, Linux abstract socket
 * "sp2k/<name>"); released at once. 0 if it worked, else the errno. */
int os_probe_claim_name(const char *name);

/* Socket names on Linux (abstract namespace, no file): "sp2k/<name>". */
#define OS_LOOPD_NAME "loopd"

#endif
