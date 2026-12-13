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


def main(vcd, log):
    ev, tend = e2.parse_vcd(vcd)
    oe = [(t, v) for t, v in ev["D2"] if t > 0]
    pwm = [t for t, v in ev["D3"] if v == 1]
    rises = [t for t, v in ev["D0"] if v == 1]
    text = open(log).read()
    episodes = re.findall(r"angle_implausible: \d+ readings in a row rejected \(last (-?[\d.]+) deg, ([a-z ]+)\)", text)
    rejected = max(int(n) for n in re.findall(r"(\d+) readings rejected so far", text) or ["0"])
    status = json.loads(text.strip().splitlines()[-1])
    arm = next((t for t, v in oe if v == 0), None)
    cut = next((t for t, v in oe if v == 1 and arm and t > arm), None)
    print(f"capture: {tend:.1f} s, {len(rises):,} loop cycles on the timing pin, longest gap "
          f"{max(b - a for a, b in zip(rises, rises[1:])) * 1e3:.2f} ms (period 2 ms)")
    print(f"outputs on (armed) at {arm:.3f} s, cut at {cut:.3f} s; servo pulses started after the cut: "
          f"{sum(1 for x in pwm if x > cut)}; last pulse before it: {(cut - max(x for x in pwm if x < cut)) * 1e3:.1f} ms earlier")
    print(f"jointd: {len(episodes)} rejected stretches while the wire came out "
          f"({sum(1 for _, k in episodes if k == 'out of range')} out of range, "
          f"{sum(1 for _, k in episodes if k != 'out of range')} implausible jumps), {rejected} readings rejected; "
          f"out-of-range readings at {min(float(a) for a, k in episodes if k == 'out of range'):.1f} to "
          f"{max(float(a) for a, k in episodes if k == 'out of range'):.1f} deg")
    print(f"watchdog: trips {status['trips']}, last trip {status['last_trip']}; loop: missed {status['missed']}, "
          f"degraded {status['degraded']} cycles (held, no new input), outputs {status['outputs']}")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
