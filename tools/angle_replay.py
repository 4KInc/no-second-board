#!/usr/bin/env python3
"""Replay jointd's angle plausibility check over recorded real-joint runs.

    python3 tools/angle_replay.py [results/detect-qnx-real-*.csv]

The limits are read from include/angle_check.h and include/ul_shm.h, so this
checks the values jointd is built with. The CSVs are the detection runs'
recordings of jointd's published samples (pos_mdeg, t_ns), taken while the
servo was driving, held by hand and pushed into obstacles. A trip on any of
them means the limits are too tight for this joint: exit status 1.
"""
import csv
import glob
import re
import sys


def define(path, name):
    m = re.search(rf"#define\s+{name}\s+\(?(-?\d+)", open(path).read())
    if not m:
        sys.exit(f"angle_replay: {name} not found in {path}")
    return int(m.group(1))


H, S = "include/angle_check.h", "include/ul_shm.h"
MARGIN, FLOOR, RATE, AFTER = (define(H, n) for n in
                              ("ANGLE_RANGE_MARGIN_MDEG", "ANGLE_JUMP_FLOOR_MDEG", "ANGLE_MAX_RATE_MDEG_S", "ANGLE_TRIP_AFTER"))
LO, HI = define(S, "UL_SERVO_MIN_MDEG") - MARGIN, define(S, "UL_SERVO_MAX_MDEG") + MARGIN


def replay(rows):
    """Same rules as src/angle_check.c. Returns (readings, implausible, longest run, trips, largest step deg)."""
    ref = None
    run = trips = bad = 0
    longest = 0
    step = 0.0
    prev = None
    for t, p in rows:
        if prev is not None:
            step = max(step, abs(p - prev) / 1000)
        prev = p
        ok = LO <= p <= HI
        if ok and ref is not None:
            dt = min(max(t - ref[0], 0), 10_000_000_000)
            ok = abs(p - ref[1]) <= FLOOR + dt * RATE // 1_000_000_000
        if ok:
            ref, run = (t, p), 0
            continue
        bad += 1
        run += 1
        longest = max(longest, run)
        if run == AFTER:
            trips += 1
    return len(rows), bad, longest, trips, step


def main(paths):
    paths = paths or sorted(glob.glob("results/detect-qnx-real-*.csv"))
    print(f"limits: {LO / 1000:.0f}..{HI / 1000:.0f} deg, jump over {FLOOR / 1000:.0f} deg + {RATE / 1000:.0f} deg/s, "
          f"{AFTER} in a row trip")
    print("| Run | Readings | Largest step, deg | Implausible | Longest run | Trips |")
    print("|---|---:|---:|---:|---:|---:|")
    tot = [0, 0, 0]
    for p in paths:
        with open(p) as f:
            rows = [(int(r["t_ns"]), int(r["pos_mdeg"])) for r in csv.DictReader(f)]
        n, bad, longest, trips, step = replay(rows)
        tot = [tot[0] + n, tot[1] + bad, tot[2] + trips]
        print(f"| `{p}` | {n:,} | {step:.2f} | {bad} | {longest} | {trips} |")
    print(f"\n{len(paths)} runs, {tot[0]:,} readings: {tot[1]} implausible, {tot[2]} trips")
    return 1 if tot[2] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
