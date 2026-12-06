#!/usr/bin/env python3
"""Summarise an advisor demo log (results/advisor-demo-*.log).

    python3 tools/advisor_demo.py results/advisor-demo-qnx-....log

Per scenario: the fault and when it was injected, every alarm the advisor
raised and every advice it sent (with loopd's answer), each timed from the
fault on CLOCK_MONOTONIC, and where the setpoint and joint ended up.
"""
import json
import re
import sys


def main(path):
    lines = open(path).read().splitlines()
    events = [json.loads(l) for l in lines if l.startswith("{\"event\"")]
    scen = []
    for i, l in enumerate(lines):
        if l.startswith("== ") and l[3:] in ("clean", "wall", "load", "power"):
            s = {"name": l[3:], "t0": None, "fault": None, "t_fault": None, "after": []}
            for m in lines[i + 1:]:
                if m.startswith("== "):
                    break
                if "t_ns_start" in m:
                    s["t0"] = int(m.split()[-1])
                mm = re.search(r"fault (.*) at t_ns (\d+)", m)
                if mm:
                    s["fault"], s["t_fault"] = mm.group(1), int(mm.group(2))
                if m.strip().startswith(("setpoint", "advise")):
                    s["after"].append(m.strip())
            scen.append(s)
    end = [int(l.split()[-1]) for l in lines if l.startswith("== end")]
    for k, s in enumerate(scen):
        t_end = scen[k + 1]["t0"] if k + 1 < len(scen) else (end[0] if end else 1 << 64)
        ref = s["t_fault"] or s["t0"]
        print(f"### {s['name']}: " + (f"fault `{s['fault']}`" if s["fault"] else "no fault"))
        evs = [e for e in events if "t_ns" in e and s["t0"] <= e["t_ns"] < t_end]
        if not evs:
            print("- no alarm, no advice")
        for e in evs:
            dt = (e["t_ns"] - ref) / 1e6
            if e["event"] == "advice":
                print(f"- {dt:+.0f} ms: advice {e['sent']}, loopd: {e['loopd']}")
            else:
                print(f"- {dt:+.0f} ms: {e['alarm']} {e['event']} (current {e['current_ma']} mA, expected "
                      f"{e['expected_ma']}, z {e['z']}, at {e['pos_deg']} deg)")
        for a in s["after"]:
            print(f"- after: {a}")
        print()


if __name__ == "__main__":
    main(sys.argv[1])
