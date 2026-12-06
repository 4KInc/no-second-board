#include "fake_servo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_ 3.14159265358979323846

void fake_servo_init(struct fake_servo *f, int32_t pos_mdeg, uint64_t period_ns)
{
    memset(f, 0, sizeof(*f));
    f->pos_mdeg = pos_mdeg;
    f->period_ns = period_ns;
    f->rng = 0x2545F491u;
}

const char *fake_fault_name(enum fake_fault k)
{
    static const char *n[] = { "none", "wall", "load", "powerlost" };
    return k <= FAKE_POWERLOST ? n[k] : "?";
}

int fake_servo_fault(struct fake_servo *f, const char *spec)
{
    double x;
    if (strncmp(spec, "none", 4) == 0) {
        f->fault = FAKE_NONE;
        f->load_ma = 0;
        return 0;
    }
    if (sscanf(spec, "wall %lf", &x) == 1 && x >= 0 && x <= 180) {
        f->fault = FAKE_WALL;
        f->wall_mdeg = (int32_t)lround(x * 1000);
        f->wall_side = f->pos_mdeg <= f->wall_mdeg ? -1 : +1;
        return 0;
    }
    if (sscanf(spec, "load %lf", &x) == 1 && x >= 0 && x <= 1000) {
        f->fault = FAKE_LOAD;
        f->load_ma = x;
        return 0;
    }
    if (strncmp(spec, "powerlost", 9) == 0) {
        f->fault = FAKE_POWERLOST;
        return 0;
    }
    return -1;
}

/* about N(0, 1): sum of 4 uniforms, scaled */
static double noise(struct fake_servo *f)
{
    double s = 0;
    for (int i = 0; i < 4; i++) {
        f->rng = f->rng * 1664525u + 1013904223u;
        s += (f->rng >> 8) / 16777216.0;
    }
    return (s - 2.0) * 1.7320508;
}

void fake_servo_step(struct fake_servo *f, int32_t target, bool powered, struct ul_sample *s)
{
    int64_t before = f->pos_mdeg;
    bool driven = powered && f->fault != FAKE_POWERLOST;
    double push_deg = 0;
    if (driven) {
        int64_t d = ((int64_t)target - f->pos_mdeg) / 40; /* tau ~ 46 ms */
        if (d > 700) d = 700;
        if (d < -700) d = -700;
        f->pos_mdeg += d;
        if (f->fault == FAKE_WALL) {
            if (f->wall_side < 0 && f->pos_mdeg > f->wall_mdeg)
                f->pos_mdeg = f->wall_mdeg;
            if (f->wall_side > 0 && f->pos_mdeg < f->wall_mdeg)
                f->pos_mdeg = f->wall_mdeg;
            /* at the wall and commanded past it: the servo stalls, pushing */
            double over = (double)((int64_t)target - f->wall_mdeg) / 1000.0 * -f->wall_side;
            if (f->pos_mdeg == f->wall_mdeg && over > 0)
                push_deg = over;
        }
    }
    double moved = fabs((double)(f->pos_mdeg - before)) / 1000.0;
    double dps = f->period_ns ? moved * 1e9 / (double)f->period_ns : 0;
    double cur;
    if (!powered)
        cur = 5 + 0.5 * noise(f);
    else if (f->fault == FAKE_POWERLOST)
        cur = 2 + 0.5 * noise(f);
    else {
        double pos_deg = f->pos_mdeg / 1000.0;
        cur = 55 + 25 * sin(pos_deg * PI_ / 180) + 0.9 * dps + 3 * noise(f);
        if (f->fault == FAKE_LOAD)
            cur += f->load_ma;
        if (push_deg > 0)
            cur += push_deg * 40 > 400 ? 400 : push_deg * 40;
    }
    if (cur < 0)
        cur = 0;
    f->last_current_ma = (int32_t)lround(cur);
    s->pos_mdeg = (int32_t)f->pos_mdeg;
    s->current_ma = f->last_current_ma;
}
