#!/usr/bin/env python3
"""Turn comparison runs (results/*.json from compare-run.sh) into the README table.

    python3 tools/compare.py [results/*.json]       markdown table on stdout

Rows are grouped by profile (idle, load, then the mem and disk halves of load) and sorted QNX first. Every number is
copied from the run files; only the share of the period is computed.
"""
import glob
import json
import sys

ORDER = ["qnx", "qnx-isolated", "linux-rt", "linux-rt-tuned", "linux-std"]


def us(v):
    """Percentiles in the overflow bucket (1000) mean 'at least 1000 us'."""
    return ">= 1000 us" if v >= 1000 else f"{v} us"


def kind(label, profile):
    k = label[: -len(profile) - 1] if label.endswith("-" + profile) else label
    return k


def main(paths):
    runs = []
    for p in paths or sorted(glob.glob("results/*.json")):
        with open(p) as f:
            r = json.load(f)
        r["_file"] = p
        runs.append(r)
    if not runs:
        sys.exit("no results/*.json yet: run scripts/target/compare-run.sh on the Pi, then scripts/fetch-results.sh")

    print("| Kernel | Load | Cycles | Missed | Wake-up p50 | p99 | p99.9 | p99.99 | Window max | Worst / 2 ms period "
          "| CPU temp, clock, throttling (start-end) | Run file |")
    print("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|")
    for profile in ("idle", "load", "mem", "disk"):
        rows = [r for r in runs if r["profile"] == profile]
        rows.sort(key=lambda r: (ORDER.index(kind(r["label"], profile)) if kind(r["label"], profile) in ORDER else 99,
                                 r["_file"]))
        for r in rows:
            k, w, u = r["kernel"], r["wake_us"], r["window"]
            name = f'{kind(r["label"], profile)} ({k["release"]})'
            maxb = w["max_bucket"]
            over = w.get("over_1000", 0)
            wmax = f">= 1000 us ({over} cycles)" if over else f"{maxb} us"
            period = r.get("period_us", 2000)
            share = f">= {100 * 1000 / period:.0f}%" if over else f"{100 * maxb / period:.1f}%"
            t = r.get("thermal")
            if t and "throttled_new" in t:
                thr = "none" if int(t["throttled_new"], 16) == 0 else t["throttled_new"]
                clk = f'{t["arm_mhz_start"]}' + ("" if t["arm_mhz_start"] == t["arm_mhz_end"] else f'/{t["arm_mhz_end"]}')
                therm = f'{t["temp_c_start"]:.0f}-{t["temp_c_end"]:.0f} C, {clk} MHz, {thr}'
            else:
                therm = "not logged"
            # a percentile needs ~10 samples beyond it to mean anything
            p9999 = us(w["p99_99"]) + ("" if u["cycles"] >= 100000 else " *")
            print(f'| {name} | {profile} | {u["cycles"]:,} | {u["missed"]:,} | {us(w["p50"])} | {us(w["p99"])} | '
                  f'{us(w["p99_9"])} | {p9999} | {wmax} | {share} | {therm} | `{r["_file"]}` |')
    print()
    print("Wake-up: how late the 500 Hz loop started after its tick, measured by the loop on CLOCK_MONOTONIC "
          "in 1 us buckets, after a 5 s settle. Worst / period: the window's worst wake-up as a share of the 2 ms "
          "cycle (the margin left before a deadline is missed). * p99.99 from fewer than 100,000 cycles rests on "
          "under 10 samples; treat it as indicative. Temperature, ARM clock and throttle flags: vcgencmd at the start and end of the "
          "window (sampling during it disturbs the loop); throttling = any new throttle flag during the window.")

if __name__ == "__main__":
    main(sys.argv[1:])
