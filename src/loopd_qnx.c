/*
 * loopd (QNX): the operator's (and later the AI's) way in, as a resource manager.
 *
 *   /dev/loop/status    read: one line of JSON with every counter
 *   /dev/loop/setpoint  read: current setpoint in degrees
 *                       write: new setpoint in degrees (0..180), e.g. `echo 45 > /dev/loop/setpoint`
 *   /dev/loop/arm       write anything: ask the watchdog to re-arm (turn outputs back on)
 *   /dev/loop/advise    write HOLD or BACKOFF <deg> (the AI advisor's only path); read: counters
 *
 * Owner, group and mode of each node come from loopd_core_access(); the
 * resource manager library checks them against the client's credentials
 * (including supplementary groups) when the node is opened, so a client
 * without the right refuses at open().
 *
 * The logic is in loopd_core.c (shared with the Linux front end). The loop
 * rate-limits every setpoint change itself, so a jump written here never snaps
 * the arm. loopd never sits in the loop's path: if it dies, the loop keeps its
 * last setpoint.
 */
#include "loopd_core.h"
#include "ul_rt.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <unistd.h>

static iofunc_attr_t g_attr[LOOPD_NODES];

static enum loopd_node node_of(iofunc_ocb_t *ocb)
{
    for (int i = 0; i < LOOPD_NODES; i++)
        if (ocb->attr == &g_attr[i])
            return (enum loopd_node)i;
    return LOOPD_NONE;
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
    int len = loopd_core_read(node_of(ocb), buf, sizeof(buf));
    return reply_text(ctp, msg, ocb, buf, len);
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

    st = loopd_core_write(node_of(ocb), buf);
    if (st != EOK)
        return st;
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return EOK;
}

int main(int argc, char **argv)
{
    unsigned core = 0;
    int prio = UL_PRIO_LOOPD;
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

    if (loopd_core_init() != 0) { perror("loopd: /sp2k_setpoint"); return 1; }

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

    for (int i = 0; i < LOOPD_NODES; i++) {
        mode_t mode;
        gid_t gid;
        loopd_core_access((enum loopd_node)i, &mode, &gid);
        iofunc_attr_init(&g_attr[i], S_IFNAM | mode, NULL, NULL);
        g_attr[i].uid = 0;
        g_attr[i].gid = gid;
        char path[64];
        snprintf(path, sizeof(path), "/dev/loop/%s", loopd_node_names[i]);
        if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &cf, &iof, &g_attr[i]) == -1) {
            fprintf(stderr, "loopd: resmgr_attach %s: %s\n", path, strerror(errno));
            return 1;
        }
    }

    if (ul_rt_pin_core(core) != 0) { perror("loopd: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("loopd: SCHED_FIFO"); return 1; }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) { perror("loopd: dispatch_context_alloc"); return 1; }
    printf("loopd: /dev/loop/{status,setpoint,arm,advise}, core %u, SCHED_FIFO %d, setpoint %d mdeg\n", core, prio,
           loopd_core_setpoint_mdeg());
    fflush(stdout);

    for (;;) {
        if (dispatch_block(ctp) == NULL)
            continue;
        dispatch_handler(ctp);
    }
}
