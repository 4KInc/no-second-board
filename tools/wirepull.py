#!/usr/bin/env python3
"""The bench wire pull: the servo's feedback wire pulled by hand while the joint
was armed and holding, seen by the logic analyzer and in jointd's log.

    python3 tools/wirepull.py results/wirepull-<...>.vcd.gz results/wirepull-<...>.log

The capture (as tools/e2.py: D0 loop timing pin, D2 OE, D3 servo PWM) has no
fault marker: a hand pull has no instant the Pi knows of, so the time from the
pull to the cut is not measured here; jointd's detection time is measured on the
injected fault (fault campaign, jointd sensor_implausible). This shows that a
real pulled wire is rejected, trips, and leaves no servo pulse after the cut.
"""
import json
import re
import sys

import e2


def analyze(vcd, log):
    ev, tend = e2.parse_vcd(vcd)
    oe = [(t, v) for t, v in ev["D2"] if t > 0]
    pwm = [t for t, v in ev["D3"] if v == 1]
    rises = [t for t, v in ev["D0"] if v == 1]
    text = open(log).read()
    episodes = re.findall(r"angle_implausible: \d+ readings in a row rejected \(last (-?[\d.]+) deg, ([a-z ]+)\)", text)
    oor = [float(a) for a, k in episodes if k == "out of range"]
    status = json.loads(text.strip().splitlines()[-1])
    arm = next((t for t, v in oe if v == 0), None)
    cut = next((t for t, v in oe if v == 1 and arm is not None and t > arm), None)
    return {
        "seconds": tend, "cycles": len(rises), "max_gap_ms": max(b - a for a, b in zip(rises, rises[1:])) * 1e3,
        "arm_s": arm, "cut_s": cut, "pulses_after_cut": sum(1 for x in pwm if cut is not None and x > cut),
        "last_pulse_before_ms": (cut - max(x for x in pwm if x < cut)) * 1e3 if cut is not None else None,
        "episodes": len(episodes), "out_of_range": len(oor), "jumps": len(episodes) - len(oor),
        "oor_lo": min(oor), "oor_hi": max(oor),
        "rejected": max(int(n) for n in re.findall(r"(\d+) readings rejected so far", text) or ["0"]),
        "trips": status["trips"], "last_trip": status["last_trip"], "missed": status["missed"],
        "degraded": status["degraded"], "outputs": status["outputs"],
    }


def main(vcd, log):
    w = analyze(vcd, log)
    print(f"capture: {w['seconds']:.1f} s, {w['cycles']:,} loop cycles on the timing pin, longest gap "
          f"{w['max_gap_ms']:.2f} ms (period 2 ms)")
    print(f"outputs on (armed) at {w['arm_s']:.3f} s, cut at {w['cut_s']:.3f} s; servo pulses started after the cut: "
          f"{w['pulses_after_cut']}; last pulse before it: {w['last_pulse_before_ms']:.1f} ms earlier")
    print(f"jointd: {w['episodes']} rejected stretches while the wire came out ({w['out_of_range']} out of range, "
          f"{w['jumps']} implausible jumps), {w['rejected']} readings rejected; "
          f"out-of-range readings at {w['oor_lo']:.1f} to {w['oor_hi']:.1f} deg")
    print(f"watchdog: trips {w['trips']}, last trip {w['last_trip']}; loop: missed {w['missed']}, "
          f"degraded {w['degraded']} cycles (held, no new input), outputs {w['outputs']}")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
