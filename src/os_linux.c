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

/* ---- RP1 ---- */

/* /dev/gpiomem0 on the Pi 5 kernel maps RP1's GPIO area: IO_BANK0 at offset 0,
 * SYS_RIO0 at 0x10000, PADS_BANK0 at 0x20000 (0x30000 bytes). It needs no
 * root, only the gpio group. Anything else falls back to /dev/mem. */
#define RP1_GPIOMEM_BASE 0x1f000d0000ull
#define RP1_GPIOMEM_LEN  0x30000ull

volatile uint32_t *os_map_rp1(uint64_t phys, size_t len)
{
    const char *dev = "/dev/mem";
    off_t off = (off_t)phys;
    if (phys >= RP1_GPIOMEM_BASE && phys + len <= RP1_GPIOMEM_BASE + RP1_GPIOMEM_LEN &&
        access("/dev/gpiomem0", R_OK | W_OK) == 0) {
        dev = "/dev/gpiomem0";
        off = (off_t)(phys - RP1_GPIOMEM_BASE);
    }
    int fd = open(dev, O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd == -1)
        return NULL;
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off);
    close(fd);
    return p == MAP_FAILED ? NULL : (volatile uint32_t *)p;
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
