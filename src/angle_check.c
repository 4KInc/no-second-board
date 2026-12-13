#include "angle_check.h"
#include "ul_shm.h"

void angle_check_init(struct angle_check *a)
{
    *a = (struct angle_check){ 0 };
}

enum angle_verdict angle_check_step(struct angle_check *a, int32_t mdeg, uint64_t t_ns)
{
    enum angle_verdict v = ANGLE_OK;
    if (mdeg < UL_SERVO_MIN_MDEG - ANGLE_RANGE_MARGIN_MDEG || mdeg > UL_SERVO_MAX_MDEG + ANGLE_RANGE_MARGIN_MDEG) {
        v = ANGLE_OUT_OF_RANGE;
    } else if (a->have_ref) {
        uint64_t dt = t_ns > a->ref_t_ns ? t_ns - a->ref_t_ns : 0;
        if (dt > 10000000000ull)
            dt = 10000000000ull; /* 10 s: the allowance is then far beyond the travel anyway */
        int64_t allow = ANGLE_JUMP_FLOOR_MDEG + (int64_t)(dt * (uint64_t)ANGLE_MAX_RATE_MDEG_S / 1000000000ull);
        int64_t d = (int64_t)mdeg - a->ref_mdeg;
        if (d > allow || -d > allow)
            v = ANGLE_JUMP;
    }

    if (v == ANGLE_OK) {
        a->have_ref = true;
        a->ref_mdeg = mdeg;
        a->ref_t_ns = t_ns;
        a->bad_run = 0;
        a->tripped = false;
        return v;
    }
    a->implausible++;
    if (a->bad_run < UINT32_MAX)
        a->bad_run++;
    if (!a->tripped && a->bad_run >= ANGLE_TRIP_AFTER) {
        a->tripped = true;
        a->trips++;
    }
    return v;
}

const char *angle_verdict_name(enum angle_verdict v)
{
    switch (v) {
    case ANGLE_OK: return "ok";
    case ANGLE_OUT_OF_RANGE: return "out of range";
    case ANGLE_JUMP: return "implausible jump";
    default: return "?";
    }
}
