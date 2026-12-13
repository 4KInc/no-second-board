/* Host unit tests for jointd's angle plausibility check: make test-host */
#include "angle_check.h"
#include "ul_shm.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                              \
        }                                                                            \
    } while (0)

#define P UL_SAMPLE_PERIOD_NS

int main(void)
{
    struct angle_check a;
    uint64_t t = 1000000000ull;

    /* Detection must take 10 ms or less: N samples at jointd's period. */
    CHECK((uint64_t)ANGLE_TRIP_AFTER * P <= 10000000ull);
    CHECK(ANGLE_TRIP_AFTER >= 2); /* a single glitch never trips */

    /* Normal readings across the servo's travel, moving slowly: all plausible. */
    angle_check_init(&a);
    for (int i = 0; i <= 180; i++) {
        CHECK(angle_check_step(&a, i * 1000, t) == ANGLE_OK);
        t += 10 * P;
    }
    CHECK(!a.tripped && a.implausible == 0);

    /* Out of range: beyond the travel by more than the margin. The edges are allowed. */
    angle_check_init(&a);
    CHECK(angle_check_step(&a, UL_SERVO_MIN_MDEG - ANGLE_RANGE_MARGIN_MDEG, t) == ANGLE_OK);
    angle_check_init(&a);
    CHECK(angle_check_step(&a, UL_SERVO_MIN_MDEG - ANGLE_RANGE_MARGIN_MDEG - 1, t) == ANGLE_OUT_OF_RANGE);
    angle_check_init(&a);
    CHECK(angle_check_step(&a, UL_SERVO_MAX_MDEG + ANGLE_RANGE_MARGIN_MDEG, t) == ANGLE_OK);
    angle_check_init(&a);
    CHECK(angle_check_step(&a, UL_SERVO_MAX_MDEG + ANGLE_RANGE_MARGIN_MDEG + 1, t) == ANGLE_OUT_OF_RANGE);
    angle_check_init(&a);
    CHECK(angle_check_step(&a, -71000, t) == ANGLE_OUT_OF_RANGE); /* wiper shorted to ground, this bench */

    /* Implausible jump: from 90 deg, one period later, more than the floor plus the rate allows. */
    angle_check_init(&a);
    t = 2000000000ull;
    CHECK(angle_check_step(&a, 90000, t) == ANGLE_OK);
    CHECK(angle_check_step(&a, 90000 + ANGLE_JUMP_FLOOR_MDEG, t + P) == ANGLE_OK); /* within the floor */
    angle_check_init(&a);
    CHECK(angle_check_step(&a, 90000, t) == ANGLE_OK);
    CHECK(angle_check_step(&a, 90000 + ANGLE_JUMP_FLOOR_MDEG + 5000, t + P) == ANGLE_JUMP);
    CHECK(angle_check_step(&a, 90000 - 30000, t + 2 * P) == ANGLE_JUMP);
    /* The allowance grows with the time since the last plausible reading. */
    angle_check_init(&a);
    CHECK(angle_check_step(&a, 90000, t) == ANGLE_OK);
    CHECK(angle_check_step(&a, 90000 + 30000, t + 20000000ull) == ANGLE_OK); /* 30 deg in 20 ms: 20 + 20 allowed */

    /* A single glitch: rejected, but no trip, and the next good reading resets the run. */
    angle_check_init(&a);
    t = 3000000000ull;
    CHECK(angle_check_step(&a, 90000, t) == ANGLE_OK);
    CHECK(angle_check_step(&a, -71000, t + P) == ANGLE_OUT_OF_RANGE);
    CHECK(!a.tripped && a.bad_run == 1);
    CHECK(angle_check_step(&a, 90100, t + 2 * P) == ANGLE_OK);
    CHECK(!a.tripped && a.bad_run == 0 && a.trips == 0 && a.implausible == 1);

    /* N in a row: N-1 do not trip, the Nth does; one trip per episode; a good reading clears it. */
    angle_check_init(&a);
    t = 4000000000ull;
    CHECK(angle_check_step(&a, 90000, t) == ANGLE_OK);
    for (unsigned i = 1; i < ANGLE_TRIP_AFTER; i++) {
        angle_check_step(&a, -71000, t + i * P);
        CHECK(!a.tripped);
    }
    angle_check_step(&a, -71000, t + ANGLE_TRIP_AFTER * P);
    CHECK(a.tripped && a.trips == 1);
    angle_check_step(&a, -71000, t + (ANGLE_TRIP_AFTER + 1) * P);
    CHECK(a.tripped && a.trips == 1);
    CHECK(angle_check_step(&a, 90000, t + (ANGLE_TRIP_AFTER + 2) * P) == ANGLE_OK);
    CHECK(!a.tripped && a.bad_run == 0 && a.trips == 1);

    /* Implausible jumps in a row trip the same way (a stuck-high or swapped reading). */
    angle_check_init(&a);
    CHECK(angle_check_step(&a, 60000, t) == ANGLE_OK);
    for (unsigned i = 1; i <= ANGLE_TRIP_AFTER; i++)
        CHECK(angle_check_step(&a, 150000, t + i * P) == ANGLE_JUMP);
    CHECK(a.tripped);

    /* No reference yet (first reading after a start): only the range is checked. */
    angle_check_init(&a);
    CHECK(angle_check_step(&a, 175000, t) == ANGLE_OK);

    if (failures) {
        fprintf(stderr, "test_angle_check: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_angle_check: all checks passed\n");
    return 0;
}
