/*
 * loopd_probe: checks loopd's access rules and the advise node's limits from
 * the outside, the same way on QNX and Linux, and records the exact error each
 * attempt returns. Run as root (it forks and drops to each identity):
 *
 *   loopd_probe            prints one JSON document; exit 1 if any result
 *                          differs from the expected one (both are recorded)
 *
 * Identities: root; operator (uid 1000, groups 1000 + sp2k-op); advisor
 * (uid 5210, group sp2k-advise only); other (uid 3000, no groups).
 * The setpoint loopd had before the probe is restored at the end.
 */
#include "loopd_core.h"
#include "os.h"

#include <errno.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *ename(int e)
{
    switch (e) {
    case 0: return "ok";
    case EACCES: return "EACCES";
    case EPERM: return "EPERM";
    case EINVAL: return "EINVAL";
    case ERANGE: return "ERANGE";
    case EAGAIN: return "EAGAIN";
    case EBADF: return "EBADF";
    case ENOENT: return "ENOENT";
    case EHOSTDOWN: return "EHOSTDOWN";
    case ECONNREFUSED: return "ECONNREFUSED";
    case ENOSYS: return "ENOSYS";
    default: {
        static char b[24];
        snprintf(b, sizeof(b), "errno %d", e);
        return b;
    }
    }
}

struct who { const char *name; uid_t uid; gid_t gid; gid_t groups[2]; int ngroups; };

static void sleep_ms(unsigned ms)
{
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* run one loopd call as `w` in a child; returns the errno value (or -1 if the drop failed) */
static int as(const struct who *w, const char *node, const char *text)
{
    int pfd[2];
    if (pipe(pfd) != 0)
        return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        int rc;
        if (w->uid != 0 && (setgroups(w->ngroups, w->groups) != 0 || setgid(w->gid) != 0 || setuid(w->uid) != 0))
            rc = -1;
        else {
            char out[1200];
            rc = os_loopd_call(node, text, out, sizeof(out));
        }
        if (write(pfd[1], &rc, sizeof(rc)) != (ssize_t)sizeof(rc))
            _exit(1);
        _exit(0);
    }
    close(pfd[1]);
    int rc = -1;
    if (read(pfd[0], &rc, sizeof(rc)) != (ssize_t)sizeof(rc))
        rc = -1;
    close(pfd[0]);
    waitpid(pid, NULL, 0);
    return rc;
}

static int mismatches;
static int first = 1;

static void record(const char *who, const char *op, int got, int want)
{
    if (got != want)
        mismatches++;
    printf("%s    {\"who\": \"%s\", \"op\": \"%s\", \"got\": \"%s\", \"expected\": \"%s\"}", first ? "" : ",\n", who, op,
           got < 0 ? "identity drop failed" : ename(got), ename(want));
    first = 0;
    fflush(stdout);
}

int main(void)
{
    if (getuid() != 0) {
        fprintf(stderr, "loopd_probe: run as root\n");
        return 2;
    }
    struct group *g;
    gid_t op = (g = getgrnam(LOOPD_GROUP_OP)) ? g->gr_gid : 0;
    gid_t adv = (g = getgrnam(LOOPD_GROUP_ADVISE)) ? g->gr_gid : 0;
    if (!op || !adv) {
        fprintf(stderr, "loopd_probe: groups %s and %s must exist (scripts/target/advise-groups.sh)\n", LOOPD_GROUP_OP,
                LOOPD_GROUP_ADVISE);
        return 2;
    }
    struct who root = { "root", 0, 0, { 0 }, 0 };
    struct who oper = { "operator", 1000, 1000, { 1000, op }, 2 };
    struct who advr = { "advisor", 5210, adv, { adv }, 1 };
    struct who other = { "other", 3000, 3000, { 0 }, 0 };
    const struct who *all[] = { &root, &oper, &advr, &other };

    char saved[64] = "90";
    if (os_loopd_call("setpoint", NULL, saved, sizeof(saved)) != 0) {
        fprintf(stderr, "loopd_probe: loopd not answering\n");
        return 2;
    }
    saved[strcspn(saved, "\n")] = '\0';

    printf("{\"groups\": {\"%s\": %d, \"%s\": %d},\n \"access\": [\n", LOOPD_GROUP_OP, (int)op, LOOPD_GROUP_ADVISE,
           (int)adv);
    /* expected per identity: root, operator, advisor, other */
    struct { const char *label, *node, *text; int want[4]; } ops[] = {
        { "read status", "status", NULL, { 0, 0, 0, 0 } },
        { "read setpoint", "setpoint", NULL, { 0, 0, 0, 0 } },
        { "write setpoint", "setpoint", NULL /* set below */, { 0, 0, EACCES, EACCES } },
        { "write arm", "arm", "1", { 0, EACCES, EACCES, EACCES } },
        { "read advise", "advise", NULL, { 0, EACCES, 0, EACCES } },
        { "write advise HOLD", "advise", "HOLD", { 0, EACCES, 0, EACCES } },
        { "write status", "status", "1", { EBADF, EACCES, EACCES, EACCES } },
    };
    ops[2].text = saved;
    for (unsigned i = 0; i < sizeof(ops) / sizeof(ops[0]); i++)
        for (unsigned k = 0; k < 4; k++) {
            sleep_ms(150); /* stay under the advise rate limit */
            record(all[k]->name, ops[i].label, as(all[k], ops[i].node, ops[i].text), ops[i].want[k]);
        }

    printf("\n ],\n \"advise_limits\": [\n");
    first = 1;
    /* a fresh episode: the operator's setpoint ends any earlier one */
    as(&root, "setpoint", saved);
    struct { const char *text; int want; } seq[] = {
        { "90", EINVAL },          /* a raw setpoint is not advice */
        { "SETPOINT 10", EINVAL },
        { "BACKOFF -3", EINVAL },  /* BACKOFF before HOLD */
        { "HOLD", 0 },
        { "BACKOFF 6", ERANGE },   /* more than 5 deg in one step */
        { "BACKOFF -3", 0 },
        { "BACKOFF -3", ERANGE },  /* 6 deg from the HOLD point in total */
        { "BACKOFF 2", 0 },
    };
    for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        sleep_ms(150);
        char op[48];
        snprintf(op, sizeof(op), "advise %s", seq[i].text);
        record("advisor", op, as(&advr, "advise", seq[i].text), seq[i].want);
    }
    /* rate: 30 HOLDs as fast as the advisor can send them */
    sleep_ms(500);
    int ok = 0, again = 0, otherr = 0;
    for (int i = 0; i < 30; i++) {
        int e = as(&advr, "advise", "HOLD");
        ok += e == 0;
        again += e == EAGAIN;
        otherr += e != 0 && e != EAGAIN;
    }
    printf("\n ],\n \"advise_rate\": {\"sent\": 30, \"accepted\": %d, \"EAGAIN\": %d, \"other\": %d},\n", ok, again,
           otherr);
    if (ok > 3 + 10 * 2 || again == 0 || otherr)
        mismatches++;

    as(&root, "setpoint", saved);
    char adv_status[512] = "";
    os_loopd_call("advise", NULL, adv_status, sizeof(adv_status));
    adv_status[strcspn(adv_status, "\n")] = '\0';
    printf(" \"advise_counters_after\": %s,\n \"setpoint_restored\": \"%s\",\n \"mismatches\": %d}\n",
           adv_status[0] ? adv_status : "null", saved, mismatches);
    return mismatches ? 1 : 0;
}
