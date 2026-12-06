/*
 * The simulated servo behind `jointd -f`: no I/O, host-tested
 * (tests/test_fake_servo.c).
 *
 * Position: first-order toward the target (tau ~46 ms at 500 Hz), slew-limited
 * to ~350 deg/s, frozen when unpowered.
 * Current, when powered: 55 mA + 25 mA * sin(angle) (the arm's weight)
 *   + 0.9 mA per deg/s of motion + 3 mA noise; unpowered: ~5 mA.
 *
 * Faults (fault_injector writes the spec to FAKE_FAULT_PATH and signals jointd):
 *   wall <deg>   a rigid obstruction at <deg>: the joint cannot pass it from
 *                the side it is on; pushing into it draws 40 mA per degree
 *                of target past the wall (up to +400 mA), like a stalled servo
 *   load <mA>    extra steady load (something heavy, or a hand holding the arm)
 *   powerlost    the servo's supply is gone: it stops moving, draws ~2 mA
 *   none         clear
 */
#ifndef FAKE_SERVO_H
#define FAKE_SERVO_H

#include "ul_shm.h"

#include <stdbool.h>
#include <stdint.h>

#define FAKE_FAULT_PATH "/tmp/sp2k-fake-fault"

enum fake_fault { FAKE_NONE = 0, FAKE_WALL, FAKE_LOAD, FAKE_POWERLOST };

struct fake_servo {
    int64_t pos_mdeg;
    int32_t last_current_ma;
    uint64_t period_ns;
    uint32_t rng;
    enum fake_fault fault;
    int32_t wall_mdeg;
    int wall_side;   /* -1: joint below the wall (cannot go above it), +1: above */
    double load_ma;
};

void fake_servo_init(struct fake_servo *f, int32_t pos_mdeg, uint64_t period_ns);
/* Apply a fault spec (see above). 0, or -1 if it does not parse. */
int fake_servo_fault(struct fake_servo *f, const char *spec);
void fake_servo_step(struct fake_servo *f, int32_t target_mdeg, bool powered, struct ul_sample *s);
const char *fake_fault_name(enum fake_fault k);

#endif
