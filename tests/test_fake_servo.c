/* Host tests for the fake servo (src/fake_servo.c) and its faults. */
#include "fake_servo.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
#define P 2000000ull /* 500 Hz */

static struct ul_sample s;

/* run n steps toward target; mean current over the last half */
static double run(struct fake_servo *f, int32_t target, bool powered, int n)
{
    double sum = 0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        fake_servo_step(f, target, powered, &s);
        if (i >= n / 2) {
            sum += s.current_ma;
            k++;
        }
    }
    return sum / k;
}

int main(void)
{
    struct fake_servo f;
    fake_servo_init(&f, 90000, P);

    /* holding: 55 + 25 sin(angle), about 3 mA noise */
    double at90 = run(&f, 90000, true, 2000);
    fake_servo_init(&f, 10000, P);
    double at10 = run(&f, 10000, true, 2000);
    printf("holding: %.1f mA at 90 deg (model 80.0), %.1f mA at 10 deg (model %.1f)\n", at90, at10,
           55 + 25 * sin(10 * 3.14159265 / 180));
    CHECK(fabs(at90 - 80) < 1.0, "at 90: %.1f", at90);
    CHECK(fabs(at10 - (55 + 25 * sin(10 * 3.14159265 / 180))) < 1.0, "at 10: %.1f", at10);
    double ss = 0, sm = 0;
    for (int i = 0; i < 5000; i++) {
        fake_servo_step(&f, 10000, true, &s);
        sm += s.current_ma;
        ss += (double)s.current_ma * s.current_ma;
    }
    double sd = sqrt(ss / 5000 - (sm / 5000) * (sm / 5000));
    printf("noise: %.2f mA standard deviation (model 3)\n", sd);
    CHECK(sd > 2.5 && sd < 3.5, "noise %.2f", sd);

    /* moving at 60 deg/s (the loop's reference ramp: 120 mdeg per cycle): +54 mA */
    fake_servo_init(&f, 60000, P);
    int32_t ref = 60000;
    double mv = 0;
    int k = 0;
    for (int i = 0; i < 500; i++) {
        ref += 120;
        fake_servo_step(&f, ref, true, &s);
        if (i > 200 && s.pos_mdeg > 70000 && s.pos_mdeg < 110000) {
            mv += s.current_ma - (55 + 25 * sin(s.pos_mdeg / 1000.0 * 3.14159265 / 180));
            k++;
        }
    }
    printf("moving at 60 deg/s: %.1f mA above holding (model 54)\n", mv / k);
    CHECK(fabs(mv / k - 54) < 3, "speed term %.1f", mv / k);

    /* wall at 100 deg, joint coming from below: stops there, pushing draws current */
    fake_servo_init(&f, 90000, P);
    CHECK(fake_servo_fault(&f, "wall 100") == 0 && f.wall_side == -1, "wall");
    run(&f, 120000, true, 1000);
    CHECK(s.pos_mdeg == 100000, "passed the wall: %d", s.pos_mdeg);
    double push = run(&f, 103000, true, 500);
    printf("wall at 100 deg: joint stops at %.1f; target 3 deg past it draws %.1f mA (holding there: %.1f)\n",
           s.pos_mdeg / 1000.0, push, 55 + 25 * sin(100 * 3.14159265 / 180));
    CHECK(push > 55 + 25 * sin(100 * 3.14159265 / 180) + 100, "push current %.1f", push);
    double away = run(&f, 95000, true, 1000);
    CHECK(abs(s.pos_mdeg - 95000) < 100 && away < 90, "backing off: pos %d current %.1f", s.pos_mdeg, away);
    /* from above the wall it blocks downward motion */
    fake_servo_init(&f, 120000, P);
    fake_servo_fault(&f, "wall 100");
    run(&f, 80000, true, 1000);
    CHECK(f.wall_side == 1 && s.pos_mdeg == 100000, "from above: %d", s.pos_mdeg);

    /* load: steady extra current, motion unaffected */
    fake_servo_init(&f, 90000, P);
    fake_servo_fault(&f, "load 40");
    double ld = run(&f, 90000, true, 2000);
    CHECK(fabs(ld - 120) < 1.0, "load %.1f", ld);

    /* power lost: does not move, ~2 mA */
    fake_servo_init(&f, 90000, P);
    fake_servo_fault(&f, "powerlost");
    double pl = run(&f, 120000, true, 1000);
    CHECK(s.pos_mdeg == 90000 && pl < 4, "powerlost pos %d current %.1f", s.pos_mdeg, pl);
    fake_servo_fault(&f, "none");
    run(&f, 120000, true, 1000);
    CHECK(abs(s.pos_mdeg - 120000) < 100, "after clear %d", s.pos_mdeg);

    /* unpowered: frozen, ~5 mA */
    int32_t before = s.pos_mdeg;
    double off = run(&f, 30000, false, 1000);
    CHECK(s.pos_mdeg == before && fabs(off - 5) < 1, "unpowered pos %d current %.1f", s.pos_mdeg, off);

    CHECK(fake_servo_fault(&f, "wall") == -1 && fake_servo_fault(&f, "wall 200") == -1 &&
              fake_servo_fault(&f, "teleport 3") == -1, "bad specs accepted");

    if (fails) {
        printf("test_fake_servo: %d FAILED\n", fails);
        return 1;
    }
    printf("test_fake_servo: all checks passed\n");
    return 0;
}
