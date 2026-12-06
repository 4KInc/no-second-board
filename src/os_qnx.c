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
#include <sys/neutrino.h>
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
    t->chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (t->chid == -1)
        return -1;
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
