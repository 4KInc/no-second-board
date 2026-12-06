/* Host unit test for the per-cycle decision: cc -Iinclude tests/test_loop_logic.c src/loop_logic.c */
#include "loop_logic.h"
#include "ul_shm.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static struct ul_step_in fresh_in(uint64_t now, int32_t pos, int32_t sp)
{
    struct ul_step_in in = { true, pos, now - 500000, now, sp, INT32_MAX };
    return in;
}

int main(void)
{
    struct ul_ctl c;
    struct ul_step_out out;
    uint64_t now = 10ull * 1000000000ull;

    /* Fresh input: commands, not stale. */
    ul_ctl_init(&c, 90000);
    struct ul_step_in in = fresh_in(now, 80000, 90000);
    ul_ctl_step(&c, &in, &out);
    CHECK(!out.stale);
    CHECK(out.write_command);
    CHECK(out.target_mdeg > 90000); /* below setpoint -> push up */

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
    in = fresh_in(now, 90000, 120000);
    ul_ctl_step(&c, &in, &out);
    int32_t held = out.target_mdeg;
    in.have_sample = false;
    int entered = 0;
    for (unsigned i = 1; i <= UL_SAFE_AFTER; i++) {
        ul_ctl_step(&c, &in, &out);
        CHECK(out.target_mdeg == held);
        if (out.enter_safe) {
            entered++;
            CHECK(i == UL_SAFE_AFTER);
        }
    }
    CHECK(entered == 1);
    CHECK(c.safe);
    ul_ctl_step(&c, &in, &out); /* no second entry */
    CHECK(!out.enter_safe);

    /* Recovery needs UL_RECOVER_AFTER fresh cycles in a row. */
    in = fresh_in(now, 90000, 90000);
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
    CHECK(c.integ == 0);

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

    /* AI limit clamps the correction around the setpoint. */
    ul_ctl_init(&c, 90000);
    in = fresh_in(now, 0, 90000);
    in.limit_mdeg = 5000;
    ul_ctl_step(&c, &in, &out);
    CHECK(out.target_mdeg == 95000);

    /* Output stays inside the servo range. */
    ul_ctl_init(&c, 90000);
    in = fresh_in(now, 0, 179000);
    ul_ctl_step(&c, &in, &out);
    CHECK(out.target_mdeg == UL_SERVO_MAX_MDEG);

    /* A sample time in the future (clock confusion) is treated as stale, not fresh. */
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
