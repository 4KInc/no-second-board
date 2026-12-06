#include "loop_logic.h"
#include "ul_shm.h"

static int32_t clamp32(int64_t v, int32_t lo, int32_t hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return (int32_t)v;
}

void ul_ctl_init(struct ul_ctl *c, int32_t start_target_mdeg)
{
    c->kp_milli = 300;
    c->ki_milli = 5;
    c->integ = 0;
    c->integ_limit = 2000000; /* bounds the integral term to ~10 degrees at ki=5 */
    c->stale_run = 0;
    c->fresh_run = 0;
    c->safe = false;
    c->last_target = start_target_mdeg;
}

void ul_ctl_step(struct ul_ctl *c, const struct ul_step_in *in, struct ul_step_out *out)
{
    out->enter_safe = false;
    out->leave_safe = false;

    bool fresh = in->have_sample && in->now_ns >= in->sample_t_ns &&
                 (in->now_ns - in->sample_t_ns) <= UL_STALE_NS;
    out->stale = !fresh;

    if (!fresh) {
        c->fresh_run = 0;
        if (c->stale_run < UINT32_MAX)
            c->stale_run++;
        if (!c->safe && c->stale_run >= UL_SAFE_AFTER) {
            c->safe = true;
            out->enter_safe = true;
        }
        /* Hold: no correction from blind data. */
        out->write_command = false;
        out->target_mdeg = c->last_target;
        return;
    }

    c->stale_run = 0;
    if (c->fresh_run < UINT32_MAX)
        c->fresh_run++;
    if (c->safe && c->fresh_run >= UL_RECOVER_AFTER) {
        c->safe = false;
        c->integ = 0; /* do not wind up while the actuator was off */
        out->leave_safe = true;
    }

    int64_t err = (int64_t)in->setpoint_mdeg - in->pos_mdeg;
    if (!c->safe) {
        c->integ += err;
        if (c->integ > c->integ_limit)
            c->integ = c->integ_limit;
        if (c->integ < -c->integ_limit)
            c->integ = -c->integ_limit;
    }

    /* Outer position loop around the servo's own controller:
     * target = setpoint + P*err + I*sum(err). */
    int64_t target = (int64_t)in->setpoint_mdeg + (c->kp_milli * err) / 1000 + (c->ki_milli * c->integ) / 1000;

    int64_t lim = in->limit_mdeg;
    if (lim < 0)
        lim = 0;
    if (lim < INT32_MAX) {
        if (target > (int64_t)in->setpoint_mdeg + lim)
            target = (int64_t)in->setpoint_mdeg + lim;
        if (target < (int64_t)in->setpoint_mdeg - lim)
            target = (int64_t)in->setpoint_mdeg - lim;
    }

    c->last_target = clamp32(target, UL_SERVO_MIN_MDEG, UL_SERVO_MAX_MDEG);
    out->target_mdeg = c->last_target;
    out->write_command = true;
}
