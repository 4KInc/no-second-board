/*
 * Angle plausibility: jointd checks every reading before it publishes it.
 * Pure arithmetic, no I/O, tested on the host (tests/test_angle_check.c).
 *
 * A reading is implausible if
 *   - it is outside the servo's travel (UL_SERVO_MIN/MAX_MDEG, 0..180 deg) by
 *     more than ANGLE_RANGE_MARGIN_MDEG (a broken wiper or ground wire reads
 *     far outside it: on this bench, wiper to ground is about -71 deg), or
 *   - it is further from the last plausible reading than ANGLE_JUMP_FLOOR_MDEG
 *     plus ANGLE_MAX_RATE_MDEG_S times the time since that reading.
 * The range is the travel the loop may command (loopd accepts 0..180), not the
 * two calibration points (30 and 150 deg here), which legal setpoints exceed.
 *
 * The jump limits are wide on purpose: the real joint's reading moves up to
 * about 15 deg from one sample to the next while the servo is driving (motor
 * noise on the pot). tools/angle_replay.py replays this check over the
 * recorded real-joint runs in results/, prints the largest step of each, and
 * must find no trip (make test-host runs it).
 *
 * An implausible reading is not published (the loop holds, as for a missing
 * sample). ANGLE_TRIP_AFTER implausible readings in a row trip: jointd raises
 * angle_implausible in /sp2k_samples, the loop requests the safe state with
 * reason "angle", and the watchdog cuts the outputs (trip angle_implausible).
 * One plausible reading ends the episode; the outputs stay off until a re-arm.
 */
#ifndef ANGLE_CHECK_H
#define ANGLE_CHECK_H

#include <stdbool.h>
#include <stdint.h>

#define ANGLE_RANGE_MARGIN_MDEG 10000   /* 10 deg beyond each end of the travel */
#define ANGLE_JUMP_FLOOR_MDEG   20000   /* 20 deg: above the largest recorded step (about 15 deg) */
#define ANGLE_MAX_RATE_MDEG_S   1000000 /* 1000 deg/s on top of the floor */
#define ANGLE_TRIP_AFTER        5u      /* 5 x 1.163 ms = 5.8 ms of implausible readings */

enum angle_verdict { ANGLE_OK = 0, ANGLE_OUT_OF_RANGE, ANGLE_JUMP };

struct angle_check {
    bool have_ref;        /* a plausible reading has been seen */
    int32_t ref_mdeg;     /* the last plausible reading */
    uint64_t ref_t_ns;
    uint32_t bad_run;     /* implausible readings in a row */
    bool tripped;         /* bad_run reached ANGLE_TRIP_AFTER; cleared by a plausible reading */
    uint64_t implausible; /* implausible readings, total */
    uint64_t trips;       /* episodes that tripped */
};

void angle_check_init(struct angle_check *a);
/* Judge one reading taken at t_ns. Updates the run, the trip and the reference. */
enum angle_verdict angle_check_step(struct angle_check *a, int32_t mdeg, uint64_t t_ns);
const char *angle_verdict_name(enum angle_verdict v);

#endif
