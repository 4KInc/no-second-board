/* Host unit test for the per-cycle decision: make test-host */
#include "loop_logic.h"
#include "ul_shm.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);     \
            failures++;                                                                  \
        }                                                                                \
    } while (0)

static struct ul_step_in fresh_in(uint64_t now, int32_t pos, int32_t sp)
{
    struct ul_step_in in = { true, pos, now - 500000, now, sp, true, false };
    return in;
}

int main(void)
{
    struct ul_ctl c;
    struct ul_step_out out;
    uint64_t now = 10ull * 1000000000ull;

    /* Fresh input, outputs on: commands, not stale, pushes toward the setpoint. */
    ul_ctl_init(&c, 90000);
    struct ul_step_in in = fresh_in(now, 80000, 90000);
    ul_ctl_step(&c, &in, &out);
    CHECK(!out.stale);
    CHECK(out.write_command);
    CHECK(out.target_mdeg > 90000);

    /* Sample exactly at the stale bound is still fresh; one ns older is stale. */
    in.sample_t_ns = now - UL_STALE_NS;
    ul_ctl_step(&c, &in, &out);
    CHECK(!out.stale);
    in.sample_t_ns = now - UL_STALE_NS - 1;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.stale);
    CHECK(!out.write_command);

    /* Stale holds the last target and requests safe after UL_SAFE_AFTER cycles. */
    ul_ctl_init(&c, 90000);
    in = fresh_in(now, 90000, 90000);
    ul_ctl_step(&c, &in, &out);
    int32_t held = out.target_mdeg;
    in.have_sample = false;
    int entered = 0;
    for (unsigned i = 1; i <= UL_SAFE_AFTER; i++) {
        ul_ctl_step(&c, &in, &out);
        CHECK(out.target_mdeg == held);
        CHECK(!out.write_command);
        if (out.enter_safe) {
            entered++;
            CHECK(i == UL_SAFE_AFTER);
        }
    }
    CHECK(entered == 1);
    CHECK(c.safe);
    ul_ctl_step(&c, &in, &out); /* no second request */
    CHECK(!out.enter_safe);

    /* The request is released after UL_RECOVER_AFTER fresh cycles in a row. */
    in = fresh_in(now, 90000, 90000);
    in.outputs_on = false; /* the watchdog latched; servo limp */
    int left = 0;
    for (unsigned i = 1; i <= UL_RECOVER_AFTER; i++) {
        ul_ctl_step(&c, &in, &out);
        if (out.leave_safe) {
            left++;
            CHECK(i == UL_RECOVER_AFTER);
        }
    }
    CHECK(left == 1);
    CHECK(!c.safe);

    /* One stale cycle in the middle of recovery restarts the count. */
    ul_ctl_init(&c, 90000);
    c.safe = true;
    for (unsigned i = 0; i < UL_RECOVER_AFTER - 1; i++)
        ul_ctl_step(&c, &in, &out);
    in.have_sample = false;
    ul_ctl_step(&c, &in, &out);
    in.have_sample = true;
    ul_ctl_step(&c, &in, &out);
    CHECK(c.safe);

    /* Outputs off: follow the measured position, no stored error. */
    ul_ctl_init(&c, 90000);
    c.integ = 123456;
    in = fresh_in(now, 40000, 90000);
    in.outputs_on = false;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.write_command);
    CHECK(out.target_mdeg == 40000);
    CHECK(out.ref_mdeg == 40000);
    CHECK(c.integ == 0);

    /* Re-arm: the reference ramps from the measured position at UL_RAMP_MDEG
     * per cycle, so the first commands stay close to where the joint is. */
    in.outputs_on = true;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.ref_mdeg == 40000 + UL_RAMP_MDEG);
    CHECK(out.target_mdeg - 40000 < 1000); /* under 1 degree on the first armed cycle */
    for (int i = 0; i < 9; i++)
        ul_ctl_step(&c, &in, &out);
    CHECK(out.ref_mdeg == 40000 + 10 * UL_RAMP_MDEG);
    /* ...and stops at the setpoint without overshooting it. */
    for (int i = 0; i < 1000; i++)
        ul_ctl_step(&c, &in, &out);
    CHECK(out.ref_mdeg == 90000);

    /* Downward ramp too. */
    in.setpoint_mdeg = 89000;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.ref_mdeg == 90000 - UL_RAMP_MDEG);

    /* Output stays inside the servo range. */
    ul_ctl_init(&c, 179900);
    in = fresh_in(now, 0, 180000);
    ul_ctl_step(&c, &in, &out);
    CHECK(out.target_mdeg == UL_SERVO_MAX_MDEG);
    ul_ctl_init(&c, 100);
    in = fresh_in(now, 180000, 0);
    ul_ctl_step(&c, &in, &out);
    CHECK(out.target_mdeg == UL_SERVO_MIN_MDEG);

    /* jointd reports an implausible angle: safe requested at once, reason "angle". */
    ul_ctl_init(&c, 90000);
    in = fresh_in(now, 90000, 90000);
    ul_ctl_step(&c, &in, &out);
    CHECK(!c.safe && c.safe_reason == UL_SAFE_NONE);
    in.have_sample = false; /* jointd publishes no implausible reading */
    in.angle_implausible = true;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.enter_safe && c.safe && c.safe_reason == UL_SAFE_ANGLE);
    CHECK(!out.write_command); /* hold, as for any missing sample */
    ul_ctl_step(&c, &in, &out);
    CHECK(!out.enter_safe); /* one request per episode */
    /* Fresh samples while the flag is still up do not release the request. */
    in = fresh_in(now, 90000, 90000);
    in.angle_implausible = true;
    for (unsigned i = 0; i < 2 * UL_RECOVER_AFTER; i++) {
        ul_ctl_step(&c, &in, &out);
        CHECK(!out.leave_safe);
    }
    CHECK(c.safe && c.safe_reason == UL_SAFE_ANGLE);
    /* Flag down: released after UL_RECOVER_AFTER fresh cycles, reason cleared. */
    in.angle_implausible = false;
    for (unsigned i = 1; i <= UL_RECOVER_AFTER; i++)
        ul_ctl_step(&c, &in, &out);
    CHECK(!c.safe && c.safe_reason == UL_SAFE_NONE);
    /* A stale-input request keeps its own reason. */
    ul_ctl_init(&c, 90000);
    in.have_sample = false;
    for (unsigned i = 0; i < UL_SAFE_AFTER; i++)
        ul_ctl_step(&c, &in, &out);
    CHECK(c.safe && c.safe_reason == UL_SAFE_STALE);
    /* ...and an angle fault on top of it changes the reason (the watchdog reads it). */
    in.angle_implausible = true;
    ul_ctl_step(&c, &in, &out);
    CHECK(c.safe && c.safe_reason == UL_SAFE_ANGLE);

    /* A sample time in the future (clock confusion) is stale, not fresh. */
    in = fresh_in(now, 90000, 90000);
    in.sample_t_ns = now + 1;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.stale);

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_loop_logic: all checks passed\n");
    return EXIT_SUCCESS;
}
