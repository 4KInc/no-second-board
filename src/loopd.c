/*
 * loopd: the operator's (and later the AI's) way in, as a QNX resource manager.
 *
 *   /dev/loop/status    read: one line of JSON with every counter
 *   /dev/loop/setpoint  read: current setpoint in degrees
 *                       write: new setpoint in degrees (0..180), e.g. `echo 45 > /dev/loop/setpoint`
 *   /dev/loop/arm       write anything: ask the watchdog to re-arm (turn outputs back on)
 *
 * loopd is the only writer of /sp2k_setpoint. The loop rate-limits every
 * setpoint change itself, so a jump written here never snaps the arm. loopd
 * never sits in the loop's path: if it dies, the loop keeps its last setpoint.
 */
#include "ul_rt.h"
#include "ul_status.h"

#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <unistd.h>

static iofunc_attr_t g_attr_status, g_attr_setpoint, g_attr_arm;
static struct ul_setpoint_shm *g_spt;
static struct ul_views g_views;
static int g_wd_coid = -1;

static void spt_init(void *p)
{
    struct ul_setpoint_shm *s = p;
    atomic_store(&s->setpoint_mdeg, UL_SETPOINT_DEFAULT);
}

static int reply_text(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb, const char *text, int len)
{
    off_t off = ocb->offset;
    int n = 0;
    if (off < len) {
        n = len - (int)off;
        if ((size_t)n > msg->i.nbytes)
            n = (int)msg->i.nbytes;
    }
    _IO_SET_READ_NBYTES(ctp, n);
    if (n > 0) {
        SETIOV(ctp->iov, (char *)text + off, n);
        ocb->offset += n;
        return _RESMGR_NPARTS(1);
    }
    return _RESMGR_NPARTS(0);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, void *vocb)
{
    iofunc_ocb_t *ocb = vocb;
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK)
        return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    static char buf[1024];
    int len = 0;
    if (ocb->attr == &g_attr_status) {
        ul_views_attach(&g_views);
        struct ul_snapshot s;
        ul_snapshot_take(&g_views, &s);
        len = ul_snapshot_json(&s, buf, sizeof(buf));
    } else if (ocb->attr == &g_attr_setpoint) {
        int32_t m = atomic_load(&g_spt->setpoint_mdeg);
        len = snprintf(buf, sizeof(buf), "%d.%03d\n", m / 1000, m % 1000);
    } else {
        len = 0; /* /dev/loop/arm reads as empty */
    }
    if (len < 0)
        len = 0;
    if (len >= (int)sizeof(buf))
        len = (int)sizeof(buf) - 1;
    return reply_text(ctp, msg, ocb, buf, len);
}

static int send_arm(void)
{
    if (g_wd_coid == -1)
        g_wd_coid = name_open("ul_watchdog", 0);
    if (g_wd_coid == -1)
        return EHOSTDOWN;
    if (MsgSendPulse(g_wd_coid, -1, UL_PULSE_ARM, 0) == -1) {
        name_close(g_wd_coid); /* watchdog restarted: reconnect next time */
        g_wd_coid = name_open("ul_watchdog", 0);
        if (g_wd_coid == -1 || MsgSendPulse(g_wd_coid, -1, UL_PULSE_ARM, 0) == -1)
            return EHOSTDOWN;
    }
    return EOK;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, void *vocb)
{
    iofunc_ocb_t *ocb = vocb;
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK)
        return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char buf[64];
    size_t take = nbytes < sizeof(buf) - 1 ? nbytes : sizeof(buf) - 1;
    if (resmgr_msgget(ctp, buf, take, sizeof(msg->i)) == -1)
        return errno;
    buf[take] = '\0';

    if (ocb->attr == &g_attr_setpoint) {
        char *end;
        double deg = strtod(buf, &end);
        if (end == buf || !isfinite(deg) || deg < UL_SERVO_MIN_MDEG / 1000.0 || deg > UL_SERVO_MAX_MDEG / 1000.0)
            return EINVAL;
        atomic_store(&g_spt->setpoint_mdeg, (int32_t)lround(deg * 1000.0));
    } else if (ocb->attr == &g_attr_arm) {
        st = send_arm();
        if (st != EOK)
            return st;
    } else {
        return EBADF;
    }
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return EOK;
}

int main(int argc, char **argv)
{
    unsigned core = 0;
    int prio = 25;
    int opt;
    while ((opt = getopt(argc, argv, "c:p:h")) != -1) {
        switch (opt) {
        case 'c': core = (unsigned)atoi(optarg); break;
        case 'p': prio = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-c core] [-p prio]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    g_spt = ul_shm_create(UL_SHM_SETPOINT, sizeof(*g_spt), spt_init);
    if (!g_spt) { perror("loopd: " UL_SHM_SETPOINT); return 1; }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("loopd: dispatch_create"); return 1; }

    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    struct { const char *path; iofunc_attr_t *attr; mode_t mode; } nodes[] = {
        { "/dev/loop/status", &g_attr_status, 0444 },
        { "/dev/loop/setpoint", &g_attr_setpoint, 0664 },
        { "/dev/loop/arm", &g_attr_arm, 0220 },
    };
    for (unsigned i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++) {
        iofunc_attr_init(nodes[i].attr, S_IFNAM | nodes[i].mode, NULL, NULL);
        if (resmgr_attach(dpp, &rattr, nodes[i].path, _FTYPE_ANY, 0, &cf, &iof, nodes[i].attr) == -1) {
            fprintf(stderr, "loopd: resmgr_attach %s: %s\n", nodes[i].path, strerror(errno));
            return 1;
        }
    }

    if (ul_rt_pin_core(core) != 0) { perror("loopd: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("loopd: SCHED_FIFO"); return 1; }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) { perror("loopd: dispatch_context_alloc"); return 1; }
    printf("loopd: /dev/loop/{status,setpoint,arm}, core %u, SCHED_FIFO %d, setpoint %d mdeg\n", core, prio,
           atomic_load(&g_spt->setpoint_mdeg));
    fflush(stdout);

    for (;;) {
        if (dispatch_block(ctp) == NULL)
            continue;
        dispatch_handler(ctp);
    }
}
