#include "loopd_advise.h"
#include "ul_shm.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void advise_init(struct advise_state *a, uint64_t now_ns)
{
    memset(a, 0, sizeof(*a));
    a->tokens = ADVISE_BURST;
    a->tokens_t_ns = now_ns;
}

void advise_operator_setpoint(struct advise_state *a) { a->episode = false; }

static bool take_token(struct advise_state *a, uint64_t now_ns)
{
    if (now_ns > a->tokens_t_ns) {
        a->tokens += (double)(now_ns - a->tokens_t_ns) * 1e-9 * ADVISE_RATE_PER_S;
        if (a->tokens > ADVISE_BURST)
            a->tokens = ADVISE_BURST;
    }
    a->tokens_t_ns = now_ns;
    if (a->tokens < 1.0)
        return false;
    a->tokens -= 1.0;
    return true;
}

static bool word(const char **p, const char *w)
{
    size_t n = strlen(w);
    if (strncmp(*p, w, n) != 0)
        return false;
    *p += n;
    return true;
}

static bool rest_blank(const char *p)
{
    while (*p && isspace((unsigned char)*p))
        p++;
    return *p == '\0';
}

static int done(struct advise_state *a, int err)
{
    a->last_err = err;
    return err;
}

int advise_apply(struct advise_state *a, const char *text, uint64_t now_ns, int32_t setpoint_mdeg,
                 const struct advise_joint *j, int32_t *new_setpoint)
{
    if (!take_token(a, now_ns)) {
        a->rej_rate++;
        return done(a, EAGAIN);
    }
    const char *p = text;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (word(&p, "HOLD") && rest_blank(p)) {
        int32_t t = j->have_pos ? j->pos_mdeg : j->have_ref ? j->ref_mdeg : setpoint_mdeg;
        if (t < UL_SERVO_MIN_MDEG)
            t = UL_SERVO_MIN_MDEG;
        if (t > UL_SERVO_MAX_MDEG)
            t = UL_SERVO_MAX_MDEG;
        if (!a->episode) {
            a->episode = true;
            a->anchor_mdeg = t;
        }
        *new_setpoint = t;
        a->holds++;
        return done(a, 0);
    }
    p = text;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (word(&p, "BACKOFF") && isspace((unsigned char)*p)) {
        char *end;
        double deg = strtod(p, &end);
        if (end == p || !rest_blank(end) || !isfinite(deg)) {
            a->rej_invalid++;
            return done(a, EINVAL);
        }
        if (!a->episode) {
            a->rej_no_hold++;
            return done(a, EINVAL);
        }
        long d = lround(deg * 1000.0);
        long t = (long)setpoint_mdeg + d;
        if (d == 0 || labs(d) > ADVISE_BACKOFF_MAX_MDEG || labs(t - a->anchor_mdeg) > ADVISE_BACKOFF_MAX_MDEG ||
            t < UL_SERVO_MIN_MDEG || t > UL_SERVO_MAX_MDEG) {
            a->rej_range++;
            return done(a, ERANGE);
        }
        *new_setpoint = (int32_t)t;
        a->backoffs++;
        return done(a, 0);
    }
    a->rej_invalid++;
    return done(a, EINVAL);
}

int advise_json(const struct advise_state *a, char *buf, size_t size)
{
    return snprintf(buf, size,
                    "{\"holds\":%llu,\"backoffs\":%llu,\"rejected\":{\"rate\":%llu,\"invalid\":%llu,\"no_hold\":%llu,"
                    "\"range\":%llu},\"episode\":%s,\"anchor_mdeg\":%d,\"last_err\":%d,\"rate_per_s\":%d,\"burst\":%d,"
                    "\"backoff_max_mdeg\":%d}\n",
                    (unsigned long long)a->holds, (unsigned long long)a->backoffs, (unsigned long long)a->rej_rate,
                    (unsigned long long)a->rej_invalid, (unsigned long long)a->rej_no_hold,
                    (unsigned long long)a->rej_range, a->episode ? "true" : "false", a->episode ? a->anchor_mdeg : 0,
                    a->last_err, ADVISE_RATE_PER_S, ADVISE_BURST, ADVISE_BACKOFF_MAX_MDEG);
}
