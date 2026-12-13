#!/usr/bin/env python3
"""The fault campaign seen from outside the OS: a logic-analyzer capture checked
against the campaign's own results file.

    python3 tools/e2.py results/e2-<...>.vcd.gz results/faults-<...>.json

Capture (sigrok-cli, Saleae-compatible fx2lafw analyzer, 2 MHz, see
docs/wiring.md): D0 = loop timing pin (GPIO 22, high while the loop works),
D1 = fault marker (GPIO 27), D2 = PCA9685 OE (GPIO 17, high = outputs off),
D3 = the servo's PWM (PCA9685 channel 0), if recorded: per fault, the servo
pulses that started while OE was high (outputs off) and, in faults that did
not cut the outputs, the longest gap between servo pulses.

The marker: each fault_injector run first drives the pin low, then toggles it
at the instant of the fault, so a fault shows as an edge, sometimes preceded
by a second edge a few hundred microseconds earlier (the pin was left high by
the previous fault). The fault instant is the last edge of each cluster.
Pulses shorter than 2 us are crosstalk from the timing-pin lead next to it
(they line up with its rising edges) and are ignored.

The analyzer's clock and the Pi's run at slightly different rates (a few
parts per million), so they are matched with a straight-line fit over all the
faults; every marker must then land within 100 us of where the Pi says the
fault happened, or the file is rejected.
"""
import gzip
import json
import statistics
import sys

GLITCH_S = 2e-6
CLUSTER_S = 1e-3


def parse_vcd(fn):
    op = gzip.open if fn.endswith(".gz") else open
    scale, ids, ev, t = None, {}, {}, 0.0
    with op(fn, "rt") as h:
        for line in h:
            line = line.strip()
            if line.startswith("$timescale"):
                n, unit = line.split()[1:3]
                scale = float(n) * {"s": 1, "ms": 1e-3, "us": 1e-6, "ns": 1e-9, "ps": 1e-12}[unit]
            elif line.startswith("$var"):
                p = line.split()
                ids[p[3]] = p[4]
                ev[p[4]] = []
            elif line.startswith("#"):
                parts = line.split()
                t = int(parts[0][1:]) * scale
                for p in parts[1:]:
                    ev[ids[p[1:]]].append((t, int(p[0])))
    return ev, t


def marker_faults(d1):
    clean = []
    for (ta, va), (tb, _) in zip(d1, d1[1:] + [(float("inf"), None)]):
        if tb - ta >= GLITCH_S and ta > 0 and (not clean or clean[-1][1] != va):
            clean.append((ta, va))
    faults = []
    for t, _ in clean:
        if faults and t - faults[-1] < CLUSTER_S:
            faults[-1] = t
        else:
            faults.append(t)
    return faults


def analyze(vcd, fj):
    """Match a capture to its campaign file; returns the per-fault rows and a summary."""
    ev, tend = parse_vcd(vcd)
    rises = [t for t, v in ev["D0"] if v == 1]
    oe = ev["D2"]
    pwm = [t for t, v in ev.get("D3", []) if v == 1]
    marks = marker_faults(ev["D1"])
    camp = [f for f in json.load(open(fj))["faults"] if "t_fault_ns" in f]
    if len(marks) != len(camp):
        sys.exit(f"e2: {len(marks)} marker faults in the capture, {len(camp)} in {fj}")
    # the two crystals differ by a few ppm: fit analyzer time = a + b * Pi time
    pi = [f["t_fault_ns"] / 1e9 for f in camp]
    mp, mm = statistics.fmean(pi), statistics.fmean(marks)
    # one fault (a filmed take) leaves nothing to fit: the clocks are then taken as running at the same rate
    slope = (sum((x - mp) * (y - mm) for x, y in zip(pi, marks)) / sum((x - mp) ** 2 for x in pi)) if len(pi) > 1 else 1.0
    icpt = mm - slope * mp
    resid = [abs(m - (icpt + slope * x)) for m, x in zip(marks, pi)]
    if max(resid) > 1e-4:
        sys.exit(f"e2: marker and campaign times disagree by up to {max(resid) * 1e3:.3f} ms after the clock fit")

    out = []
    for i, (m, f) in enumerate(zip(marks, camp)):
        nxt = marks[i + 1] if i + 1 < len(marks) else float("inf")
        rise = next((t for t, v in oe if v == 1 and m < t < min(m + 3, nxt)), None)
        win = [x for x in rises if m - 0.01 < x < m + 1.5]
        gap = max((y - x for x, y in zip(win, win[1:])), default=0.0)
        row_pwm = {}
        if pwm:
            if rise is not None:
                fall = next((t for t, v in oe if v == 0 and t > rise), tend)
                row_pwm["pwm_pulses_while_off"] = sum(1 for x in pwm if rise < x < fall)
                row_pwm["pwm_first_after_on_ms"] = round((next((x for x in pwm if x >= fall), tend) - fall) * 1e3, 3)
            else:
                pw = [x for x in pwm if m - 0.1 < x < m + 1.5]
                row_pwm["pwm_longest_gap_ms"] = round(max((y - x for x, y in zip(pw, pw[1:])), default=0.0) * 1e3, 3)
        out.append({**row_pwm, "target": f["target"], "fault": f["fault"], "sw_tripped": bool(f.get("tripped")),
                    "sw_time_to_safe_ms": f.get("time_to_safe_ms"),
                    "ext_time_to_safe_ms": round((rise - m) * 1e3, 3) if rise else None,
                    "ext_longest_cycle_gap_ms": round(gap * 1e3, 3)})
    both = [r for r in out if r["sw_tripped"] and r["ext_time_to_safe_ms"] is not None]
    survived = [r for r in out if r["target"] != "control_loop"]
    summary = {
        "seconds": tend, "cycles": len(rises), "faults": len(out),
        "ppm": (slope - 1) * 1e6, "marker_resid_us": max(resid) * 1e6,
        "trips_agree": all((r["ext_time_to_safe_ms"] is not None) == r["sw_tripped"] for r in out),
        "trips": len(both),
        "max_diff_us": max((abs(r["ext_time_to_safe_ms"] - r["sw_time_to_safe_ms"]) for r in both), default=0.0) * 1e3,
        "survived": len(survived),
        "survived_max_gap_ms": max((r["ext_longest_cycle_gap_ms"] for r in survived), default=None),
        "pwm": bool(pwm), "pwm_pulses": len(pwm),
    }
    if pwm:
        cut = [r for r in out if "pwm_pulses_while_off" in r]
        kept = [r for r in out if "pwm_longest_gap_ms" in r]
        summary.update({"pwm_cuts": len(cut), "pwm_pulses_while_off": sum(r["pwm_pulses_while_off"] for r in cut),
                        "pwm_kept": len(kept), "pwm_kept_max_gap_ms": max((r["pwm_longest_gap_ms"] for r in kept), default=None)})
    return out, summary


def main():
    out, sm = analyze(sys.argv[1], sys.argv[2])
    rows = {}
    for r in out:
        rows.setdefault((r["target"], r["fault"]), []).append(r)
    print(f"capture: {sm['seconds']:.1f} s, {sm['cycles']:,} loop cycles seen on the timing pin, {sm['faults']} faults")
    print(f"clocks: the analyzer's runs {sm['ppm']:+.1f} ppm against the Pi's; after that fit every marker is "
          f"within {sm['marker_resid_us']:.0f} us of the Pi's own fault time")
    print()
    print("| Fault | n | Outputs cut (analyzer) | Time to safe, analyzer, ms (median / max) | Pi's own, ms (median / max) "
          "| Largest difference, us | Longest gap between cycles, ms |")
    print("|---|---:|---|---:|---:|---:|---:|")
    for (tg, fl), rs in rows.items():
        both = [r for r in rs if r["sw_tripped"] and r["ext_time_to_safe_ms"] is not None]
        ext = [r["ext_time_to_safe_ms"] for r in rs if r["ext_time_to_safe_ms"] is not None]
        if both:
            e = f"{statistics.median(ext):.3f} / {max(ext):.3f}"
            sw = [r["sw_time_to_safe_ms"] for r in both]
            s = f"{statistics.median(sw):.3f} / {max(sw):.3f}"
            d = f"{max(abs(r['ext_time_to_safe_ms'] - r['sw_time_to_safe_ms']) for r in both) * 1e3:.0f}"
        else:
            e = s = d = "-"
        print(f"| {tg} {fl} | {len(rs)} | {len(ext)} of {len(rs)} | {e} | {s} | {d} | "
              f"{max(r['ext_longest_cycle_gap_ms'] for r in rs):.2f} |")
    print()
    print(f"outputs cut exactly when the Pi says they were: {'yes' if sm['trips_agree'] else 'NO'}")
    if sm["survived"]:
        print(f"longest gap between loop cycles in the {sm['survived']} faults the loop survived: "
              f"{sm['survived_max_gap_ms']:.2f} ms (period 2 ms)")
    if sm["pwm"]:
        print(f"servo PWM (D3): {sm['pwm_pulses']:,} pulses; servo pulses started while the outputs were off, "
              f"in the {sm['pwm_cuts']} cuts: {sm['pwm_pulses_while_off']}; longest gap between servo pulses in the "
              f"{sm['pwm_kept']} faults that did not cut the outputs: "
              + (f"{sm['pwm_kept_max_gap_ms']:.2f} ms (period 20 ms)" if sm["pwm_kept"] else "none (every fault cut them)"))
    if "--json" in sys.argv:
        print(json.dumps(out))
    return 0 if sm["trips_agree"] else 1


if __name__ == "__main__":
    sys.exit(main())
