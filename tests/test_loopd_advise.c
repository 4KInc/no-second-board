/* Host tests for loopd's advise node logic (src/loopd_advise.c). */
#include "loopd_advise.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
#define MS 1000000ull

static struct advise_state a;
static uint64_t now;
static int32_t sp;

/* pos: the joint's measured position (fresh); the loop's reference is 1 deg further on */
static int cmd(const char *t, int32_t pos)
{
    now += 200 * MS; /* well under the rate limit unless a test says otherwise */
    int32_t n = sp;
    struct advise_joint j = { true, pos, true, pos + 1000 };
    int e = advise_apply(&a, t, now, sp, &j, &n);
    if (e == 0)
        sp = n;
    return e;
}

int main(void)
{
    advise_init(&a, 0);
    sp = 120000;

    /* nothing but HOLD and BACKOFF */
    CHECK(cmd("90", 100000) == EINVAL, "raw number accepted");
    CHECK(cmd("SETPOINT 90", 100000) == EINVAL, "SETPOINT accepted");
    CHECK(cmd("HOLDX", 100000) == EINVAL, "HOLDX accepted");
    CHECK(cmd("BACKOFF", 100000) == EINVAL, "BACKOFF without a number accepted");
    CHECK(cmd("BACKOFF 2x", 100000) == EINVAL, "BACKOFF 2x accepted");
    CHECK(cmd("BACKOFF nan", 100000) == EINVAL, "BACKOFF nan accepted");
    CHECK(sp == 120000, "setpoint moved by a rejected write");

    /* BACKOFF needs a HOLD first */
    CHECK(cmd("BACKOFF -3", 100000) == EINVAL, "BACKOFF outside an episode accepted");
    CHECK(a.rej_no_hold == 1, "no_hold not counted");

    /* HOLD: setpoint := the measured position (stop, and stop pushing) */
    CHECK(cmd("HOLD\n", 100000) == 0 && sp == 100000, "HOLD -> %d", sp);
    CHECK(a.episode && a.anchor_mdeg == 100000, "anchor %d", a.anchor_mdeg);

    /* BACKOFF: bounded per step and in total around the anchor */
    CHECK(cmd("BACKOFF 6", 100000) == ERANGE, "6 deg accepted");
    CHECK(cmd("BACKOFF 0", 100000) == ERANGE, "0 deg accepted");
    CHECK(cmd("BACKOFF -3", 100000) == 0 && sp == 97000, "BACKOFF -3 -> %d", sp);
    CHECK(cmd("BACKOFF -2", 100000) == 0 && sp == 95000, "BACKOFF -2 -> %d", sp);
    CHECK(cmd("BACKOFF -0.5", 100000) == ERANGE && sp == 95000, "walked past the band: %d", sp);
    CHECK(cmd("BACKOFF 4.5", 100000) == 0 && sp == 99500, "back toward the anchor -> %d", sp);
    /* a second HOLD does not move the anchor, so HOLD+BACKOFF cannot walk */
    CHECK(cmd("HOLD", 96000) == 0 && sp == 96000 && a.anchor_mdeg == 100000, "HOLD in episode: sp %d anchor %d", sp,
          a.anchor_mdeg);
    CHECK(cmd("BACKOFF -2", 96000) == ERANGE, "walked via a second HOLD");

    /* the operator's setpoint ends the episode */
    advise_operator_setpoint(&a);
    sp = 30000;
    CHECK(cmd("BACKOFF 1", 30000) == EINVAL, "BACKOFF after operator setpoint accepted");
    CHECK(cmd("HOLD", 25000) == 0 && a.anchor_mdeg == 25000, "new episode anchor %d", a.anchor_mdeg);

    /* servo range */
    advise_operator_setpoint(&a);
    sp = 1000;
    CHECK(cmd("HOLD", 1000) == 0, "HOLD at 1 deg");
    CHECK(cmd("BACKOFF -2", 1000) == ERANGE, "below 0 deg accepted");

    /* HOLD without a fresh sample: the loop's reference; without the loop: the setpoint */
    advise_operator_setpoint(&a);
    sp = 45000;
    now += 200 * MS;
    int32_t n = 0;
    struct advise_joint noj = { false, 0, true, 47000 };
    CHECK(advise_apply(&a, "HOLD", now, sp, &noj, &n) == 0 && n == 47000, "HOLD without sample -> %d", n);
    advise_operator_setpoint(&a);
    now += 200 * MS;
    noj.have_ref = false;
    CHECK(advise_apply(&a, "HOLD", now, sp, &noj, &n) == 0 && n == 45000, "HOLD without loop -> %d", n);
    struct advise_joint jj = { true, sp, true, sp };

    /* rate limit: a burst of ADVISE_BURST, then about ADVISE_RATE_PER_S */
    advise_init(&a, now);
    unsigned ok = 0, again = 0;
    for (int i = 0; i < 1000; i++) { /* 1000 writes in 1 s */
        now += 1 * MS;
        int32_t m;
        int e = advise_apply(&a, "HOLD", now, sp, &jj, &m);
        ok += e == 0;
        again += e == EAGAIN;
    }
    printf("rate limit: 1000 HOLDs in 1 s -> %u accepted, %u EAGAIN (burst %d + %d/s)\n", ok, again, ADVISE_BURST,
           ADVISE_RATE_PER_S);
    CHECK(ok >= ADVISE_RATE_PER_S && ok <= ADVISE_BURST + ADVISE_RATE_PER_S + 1, "accepted %u", ok);
    CHECK(again == 1000 - ok, "rejections not EAGAIN");
    /* malformed writes cost tokens too */
    now += 10000 * MS;
    for (int i = 0; i < ADVISE_BURST; i++)
        advise_apply(&a, "junk", now, sp, &jj, &n);
    CHECK(advise_apply(&a, "HOLD", now, sp, &jj, &n) == EAGAIN, "junk did not cost tokens");

    char buf[512];
    advise_json(&a, buf, sizeof(buf));
    printf("advise status: %s", buf);
    if (fails) {
        printf("test_loopd_advise: %d FAILED\n", fails);
        return 1;
    }
    printf("test_loopd_advise: all checks passed\n");
    return 0;
}
