#!/usr/bin/env python3
"""Fault campaign results (results/faults-*.json) -> the README table.

    python3 tools/faults.py [results/faults-*.json]

Per fault type: how many were injected, missed deadlines of the loop across
them, how many times the watchdog cut the outputs (a trip is the designed safe
reaction when the loop loses its input or its heartbeat, not a failure), time
to safe (fault -> outputs cut, from the watchdog's own timestamp), and restart
time: from the end of the fault (the signal for a crash or kill; the SIGKILL that
ends a freeze) to the replacement serving (drivers: their device opens again). Times are software timestamps on
CLOCK_MONOTONIC; the logic-analyzer captures are the external check.
"""
import glob
import json
import statistics
import sys


def fmt(vals):
    vals = [v for v in vals if v is not None]
    if not vals:
        return "-"
    return f"{statistics.median(vals):.1f} / {max(vals):.1f}"


def main(paths):
    for p in paths or sorted(glob.glob("results/faults-*.json")):
        with open(p) as f:
            run = json.load(f)
        print(f'**{run["os"]} {run["kernel"].split()[0]}, {run["servo"]} servo**, `{p}`\n')
        if run.get("note"):
            print(f'_{run["note"]}_\n')
        print("| Fault | Injected | Loop missed deadlines | Outputs cut (trip reason) | Time to safe, ms (median / max) "
              "| Recovery, ms (median / max) | Not measured |")
        print("|---|---:|---:|---|---:|---:|---:|")
        order = []
        groups = {}
        for f in run["faults"]:
            key = f'{f.get("target", "?")} {f.get("fault", "?")}' if "target" in f else f.get("fault", "?")
            if key not in groups:
                order.append(key)
                groups[key] = []
            groups[key].append(f)
        for key in order:
            fs = groups[key]
            ok = [f for f in fs if "error" not in f and f.get("back_after_ms") is not None]
            missed = [f["missed"] for f in ok if f.get("missed") is not None]
            missed_txt = f"{sum(missed)}" if missed else "n/a (the loop itself was killed)"
            trips = [f for f in ok if f.get("tripped")]
            reasons = sorted({f["trip_reason"] for f in trips})
            trip_txt = f"{len(trips)} of {len(ok)}" + (f' ({", ".join(reasons)})' if reasons else "")
            print(f"| {key} | {len(fs)} | {missed_txt} | {trip_txt} | {fmt([f.get('time_to_safe_ms') for f in trips])} "
                  f"| {fmt([f.get('recovery_ms') for f in ok])} | {len(fs) - len(ok)} |")
        sb = [e for e in run.get("advisor_log", []) if e.get("event") == "sandbox"]
        if sb:
            print(f"\nAI advisor starts during the campaign: {sum(1 for e in sb if e.get('ok'))} of {len(sb)} reported the sandbox fully applied.")
        elif "advisor_log" not in run:
            print("\n(Advisor sandbox reports not saved in this run: the campaign saves them since E3.)")
        print()


if __name__ == "__main__":
    main(sys.argv[1:])
