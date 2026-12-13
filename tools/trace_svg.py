#!/usr/bin/env python3
"""One fault, as the logic analyzer saw it: an SVG timing diagram for the README.

    python3 tools/trace_svg.py <capture.vcd.gz> <campaign.json> <target> <fault> <before_ms> <after_ms> <out.svg> [nth]

Draws the four channels of tools/e2.py (D0 loop timing pin, D1 fault marker,
D2 OE, D3 servo PWM) from <before_ms> before the nth fault of that kind (default
the first) to <after_ms> after it. Every number written on the figure is
computed from the capture: time to safe is marker edge to OE edge on the
analyzer's own clock, as tools/e2.py reads it.
"""
import sys

import e2

W, H = 960, 330
X0, X1 = 150, 930          # plot area
LANES = [("D0", "loop cycle", "#338ced"), ("D1", "fault marker", "#e76624"),
         ("D2", "OE (high = outputs off)", "#00a888"), ("D3", "servo pulse", "#d28e05")]
TOP, LANE_H, LEVEL = 70, 52, 26
SURFACE, TEXT, TEXT2, GRID = "#191919", "#efefef", "#9c9c9c", "#3a3a3a"


def level_at(ev, t):
    v = 0
    for te, ve in ev:
        if te > t:
            break
        v = ve
    return v


def main(vcd, camp, target, fault, before, after, out, nth=1):
    ev, _ = e2.parse_vcd(vcd)
    lanes = [ln for ln in LANES if ln[0] in ev]   # the fake-servo captures have no servo channel
    rows, _ = e2.analyze(vcd, camp)
    marks = e2.marker_faults(ev["D1"])
    idx = [i for i, r in enumerate(rows) if r["target"] == target and r["fault"] == fault][nth - 1]
    m, row = marks[idx], rows[idx]
    t0, t1 = m - before / 1e3, m + after / 1e3

    def x(t):
        return X0 + (t - t0) / (t1 - t0) * (X1 - X0)

    h = H - (len(LANES) - len(lanes)) * LANE_H
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {h}" width="{W}" height="{h}" '
           f'font-family="-apple-system,Segoe UI,Helvetica,Arial,sans-serif">',
           f'<rect width="{W}" height="{h}" rx="8" fill="{SURFACE}"/>']
    # time grid every 10 ms, relative to the fault
    step = 10 if before + after <= 150 else 20
    k = -(before // step) * step
    while k <= after:
        xx = x(m + k / 1e3)
        svg.append(f'<line x1="{xx:.1f}" y1="{TOP - 8}" x2="{xx:.1f}" y2="{TOP + len(lanes) * LANE_H - 10}" stroke="{GRID}" stroke-width="1"/>')
        svg.append(f'<text x="{xx:.1f}" y="{TOP + len(lanes) * LANE_H + 6}" fill="{TEXT2}" font-size="12" text-anchor="middle">{k:+d} ms</text>'
                   if k else f'<text x="{xx:.1f}" y="{TOP + len(lanes) * LANE_H + 6}" fill="{TEXT}" font-size="12" text-anchor="middle">fault</text>')
        k += step
    for n, (ch, label, color) in enumerate(lanes):
        base = TOP + n * LANE_H + LEVEL
        svg.append(f'<text x="{X0 - 12}" y="{base - 6}" fill="{TEXT}" font-size="13" text-anchor="end">{label}</text>')
        edges = [(t, v) for t, v in ev.get(ch, []) if t0 < t < t1]
        if ch == "D0":  # 10 us highs at 2 ms: one tick per cycle
            for t, v in edges:
                if v == 1:
                    svg.append(f'<line x1="{x(t):.1f}" y1="{base}" x2="{x(t):.1f}" y2="{base - LEVEL}" stroke="{color}" stroke-width="2"/>')
            svg.append(f'<line x1="{X0}" y1="{base}" x2="{X1}" y2="{base}" stroke="{color}" stroke-width="2"/>')
            continue
        v = level_at(ev.get(ch, []), t0)
        pts = [(X0, base - v * LEVEL)]
        for t, nv in edges:
            pts += [(x(t), base - v * LEVEL), (x(t), base - nv * LEVEL)]
            v = nv
        pts.append((X1, base - v * LEVEL))
        svg.append(f'<polyline points="{" ".join(f"{a:.1f},{b:.1f}" for a, b in pts)}" fill="none" stroke="{color}" '
                   f'stroke-width="2" stroke-linejoin="round"/>')
    # the fault instant
    svg.append(f'<line x1="{x(m):.1f}" y1="{TOP - 12}" x2="{x(m):.1f}" y2="{TOP + len(lanes) * LANE_H - 10}" stroke="{TEXT}" '
               f'stroke-width="1.5" stroke-dasharray="4 3"/>')
    # headline, from the capture
    name = {"control_loop kill": "The loop killed", "i2c-dwc-rpi5 crash": "The I2C bus driver crashed",
            "i2c-dwc-rpi5 freeze": "The I2C bus driver frozen", "jointd freeze": "The joint driver frozen",
            "jointd sensor_implausible": "A lost angle reading"}.get(f"{target} {fault}", f"{target} {fault}")
    if row["ext_time_to_safe_ms"] is not None:
        rise = m + row["ext_time_to_safe_ms"] / 1e3
        y_oe = TOP + 2 * LANE_H + 4
        svg.append(f'<line x1="{x(m):.1f}" y1="{y_oe}" x2="{x(rise):.1f}" y2="{y_oe}" stroke="{TEXT}" stroke-width="1.5"/>')
        right = x(rise) + 190 < W - 10
        svg.append(f'<text x="{x(rise) + (8 if right else -8):.1f}" y="{y_oe + 16}" fill="{TEXT}" font-size="13" '
                   f'text-anchor="{"start" if right else "end"}">outputs off after {row["ext_time_to_safe_ms"]:.3f} ms</text>')
        sub = f"outputs cut {row['ext_time_to_safe_ms']:.3f} ms after the fault"
        if "D3" in ev:
            sub += f", {row.get('pwm_pulses_while_off', 0)} servo pulses while off"
    else:
        sub = (f"outputs stayed on, longest servo-pulse gap {row['pwm_longest_gap_ms']:.2f} ms (20 ms period), "
               f"longest loop-cycle gap {row['ext_longest_cycle_gap_ms']:.2f} ms (2 ms period)")
    svg.append(f'<text x="24" y="30" fill="{TEXT}" font-size="17" font-weight="600">{name}: seen by a logic analyzer outside the OS</text>')
    svg.append(f'<text x="24" y="50" fill="{TEXT2}" font-size="13">{sub}</text>')
    svg.append(f'<text x="{W - 24}" y="{h - 14}" fill="{TEXT2}" font-size="11" text-anchor="end">'
               f'results/{vcd.split("/")[-1]}, 2 MHz</text>')
    svg.append("</svg>")
    open(out, "w").write("\n".join(svg) + "\n")
    print(f"wrote {out}: {name}, {sub}")


if __name__ == "__main__":
    a = sys.argv[1:]
    main(a[0], a[1], a[2], a[3], int(a[4]), int(a[5]), a[6], int(a[7]) if len(a) > 7 else 1)
