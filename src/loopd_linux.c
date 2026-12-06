/*
 * loopd (Linux): the same nodes as the QNX resource manager (status, setpoint,
 * arm), served on the abstract Unix stream socket "sp2k/loopd", one request per
 * connection. Use loopctl, which speaks to either OS:
 *
 *   loopctl status        loopctl setpoint        loopctl setpoint 45        loopctl arm
 *
 * Request "<node>\n" or "<node> <text>\n"; reply "<errno> <text>".
 * Every request is checked with loopd_core_may() against the peer's uid, gid
 * and supplementary groups (SO_PEERCRED, SO_PEERGROUPS): the same owner, group
 * and mode table the QNX resource manager enforces on open. A refused request
 * gets EACCES, as the QNX open() does. The logic is in loopd_core.c.
 */
#include "loopd_core.h"
#include "os.h"
#include "ul_rt.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void reply(int fd, int err, const char *text)
{
    char out[1200];
    int n = snprintf(out, sizeof(out), "%d %s", err, text ? text : "");
    if (n > 0)
        send(fd, out, (size_t)(n < (int)sizeof(out) ? n : (int)sizeof(out) - 1), MSG_NOSIGNAL);
}

static void serve(int fd)
{
    struct timeval tv = { 0, 200000 }; /* a stalled client must not hold loopd */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char req[160];
    size_t got = 0;
    while (got < sizeof(req) - 1) {
        ssize_t r = recv(fd, req + got, sizeof(req) - 1 - got, 0);
        if (r <= 0)
            break;
        got += (size_t)r;
        if (memchr(req, '\n', got))
            break;
    }
    req[got] = '\0';
    char *nl = strchr(req, '\n');
    if (nl)
        *nl = '\0';

    char *arg = strchr(req, ' ');
    if (arg)
        *arg++ = '\0';
    enum loopd_node node = loopd_node_by_name(req);
    if (node == LOOPD_NONE) {
        reply(fd, ENOENT, "nodes: status, setpoint, arm, advise\n");
        return;
    }
    bool is_write = arg || node == LOOPD_ARM;
    struct ucred cr;
    socklen_t len = sizeof(cr);
    gid_t groups[64];
    socklen_t glen = sizeof(groups);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) != 0 ||
        getsockopt(fd, SOL_SOCKET, SO_PEERGROUPS, groups, &glen) != 0 ||
        !loopd_core_may(node, is_write, cr.uid, cr.gid, groups, (int)(glen / sizeof(gid_t)))) {
        reply(fd, EACCES, NULL);
        return;
    }
    if (is_write) {
        if (node == LOOPD_STATUS) {
            reply(fd, EBADF, NULL);
            return;
        }
        reply(fd, loopd_core_write(node, arg ? arg : "1"), NULL);
        return;
    }
    static char buf[1024];
    loopd_core_read(node, buf, sizeof(buf));
    reply(fd, 0, buf);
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
    signal(SIGPIPE, SIG_IGN);

    if (loopd_core_init() != 0) { perror("loopd: /sp2k_setpoint"); return 1; }

    int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    int n = snprintf(a.sun_path + 1, sizeof(a.sun_path) - 1, "sp2k/%s", OS_LOOPD_NAME);
    socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n);
    if (lfd == -1 || bind(lfd, (struct sockaddr *)&a, alen) != 0 || listen(lfd, 8) != 0) {
        perror("loopd: socket sp2k/" OS_LOOPD_NAME " (already running?)");
        return 1;
    }

    if (ul_rt_pin_core(core) != 0) { perror("loopd: affinity"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("loopd: SCHED_FIFO"); return 1; }

    printf("loopd: Linux, socket sp2k/%s (use loopctl), core %u, SCHED_FIFO %d, setpoint %d mdeg\n", OS_LOOPD_NAME,
           core, prio, loopd_core_setpoint_mdeg());
    fflush(stdout);

    for (;;) {
        int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
        if (fd == -1)
            continue;
        serve(fd);
        close(fd);
    }
}
