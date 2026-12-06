#!/usr/bin/env python3
"""Turn comparison runs (results/*.json from compare-run.sh) into markdown tables.

    python3 tools/compare.py [results/*.json]            results + configuration tables
    python3 tools/compare.py --readme [results/*.json]   the same, with section titles,
                                                         ready to paste into README.md

Rows are grouped by profile (idle, load, the mem and disk halves of load, llm, then
soak runs) and sorted QNX first. Every number is copied from the run files; only
the share of the period is computed. A run whose throttle/under-voltage flags
changed during the window is marked INVALID and must not be quoted.
"""
import glob
import json
import sys

ORDER = ["qnx", "qnx-isolated", "linux-rt", "linux-rt-tuned", "linux-std"]
PROFILES = ("idle", "load", "mem", "disk", "llm", "soak", "soak-full")


def us(v):
    """Percentiles in the overflow bucket (1000) mean 'at least 1000 us'."""
    return ">= 1000 us" if v >= 1000 else f"{v} us"


def kind(label, profile):
    return label[: -len(profile) - 1] if label.endswith("-" + profile) else label


def load_runs(paths):
    runs = []
    for p in paths or sorted(glob.glob("results/*.json")):
        with open(p) as f:
            r = json.load(f)
        if not isinstance(r, dict) or "label" not in r:
            continue  # not a timing run (faults, access, containment, llm-bench, ...)
        r["_file"] = p
        runs.append(r)
    return runs


def ordered(runs):
    out = []
    for profile in PROFILES:
        rows = [r for r in runs if r["profile"] == profile]
        rows.sort(key=lambda r: (ORDER.index(kind(r["label"], profile)) if kind(r["label"], profile) in ORDER else 99,
                                 r["_file"]))
        out += rows
    return out


def status(r):
    if any(l.startswith("info sim") for l in r.get("preflight", [])):
        return "simulated GPIO in a container/VM: not a timing result"
    if "valid" not in r:
        return "not checked (run predates the throttle check)"
    if r.get("valid") is False:
        return "INVALID: " + r.get("invalid_reason", "")
    fails = [l for l in r.get("preflight", []) if l.startswith("FAIL")]
    return "INVALID: preflight " + "; ".join(fails) if fails else "valid"


def thermal(r):
    t = r.get("thermal")
    if not t or "throttled_new" not in t:
        return "not recorded", "not recorded"
    clk = f'{t["arm_mhz_start"]}' + ("" if t["arm_mhz_start"] == t["arm_mhz_end"] else f' -> {t["arm_mhz_end"]}')
    thr = "none" if int(t["throttled_new"], 16) == 0 else t["throttled_new"]
    return f"{clk} MHz", f'{t["temp_c_start"]:.0f} -> {t["temp_c_end"]:.0f} C, throttling {thr}'


def results_table(runs):
    print("| Kernel / mode | Load | Cycles | Missed | p50 | p99 | p99.99 | Max | Max / 2 ms period "
          "| Clock | Temperature, throttling | Status |")
    print("|---|---|---:|---:|---:|---:|---:|---:|---:|---|---|---|")
    for r in ordered(runs):
        profile = r["profile"]
        k, w, u = r["kernel"], r["wake_us"], r["window"]
        over = w.get("over_1000", 0)
        wmax = f">= 1000 us ({over} cycles)" if over else f'{w["max_bucket"]} us'
        period = r.get("period_us", 2000)
        share = f">= {100 * 1000 / period:.0f}%" if over else f'{100 * w["max_bucket"] / period:.1f}%'
        clk, temp = thermal(r)
        # a percentile needs ~10 samples beyond it to mean anything
        p9999 = us(w["p99_99"]) + ("" if u["cycles"] >= 100000 else " *")
        print(f'| {kind(r["label"], profile)} ({k["release"]}) | {profile} | {u["cycles"]:,} | {u["missed"]:,} '
              f'| {us(w["p50"])} | {us(w["p99"])} | {p9999} | {wmax} | {share} | {clk} | {temp} | {status(r)} |')
    print()
    print("Wake-up: how late the 500 Hz loop started after its tick, measured by the loop on CLOCK_MONOTONIC "
          "in 1 us buckets, after a 5 s settle. Max / period: the window's worst wake-up as a share of the 2 ms "
          "cycle (the margin left before a deadline is missed). * p99.99 from fewer than 100,000 cycles rests on "
          "under 10 samples; treat it as indicative. Clock, temperature and throttle flags: vcgencmd before and "
          "after the window (reading them during it disturbs the loop); throttling = flags newly set during the "
          "window, which makes the run INVALID.")


def config_table(runs):
    print("| Run file | Kernel version | Boot command line | Core-3 interrupts in window | Preflight |")
    print("|---|---|---|---:|---|")
    for r in ordered(runs):
        k = r["kernel"]
        pf = r.get("preflight")
        if pf is None and "thermal" in r:
            pre = "passed (the run exists only if it did) but not stored: compare-run.sh bug, fixed after these runs"
        elif pf is None:
            pre = "not recorded (run predates preflight)"
        else:
            okc = sum(1 for l in pf if l.startswith("ok"))
            bad = [l for l in pf if l.startswith("FAIL")]
            pre = f"{okc} checks ok" + (f", FAILED: {'; '.join(bad)}" if bad else "")
        irq = r.get("cpu3_irqs")
        irq = f"{irq:,}" if isinstance(irq, int) else "n/a"
        cmd = k.get("cmdline") or "(QNX: no boot command line)"
        print(f'| `{r["_file"]}` | {k["sysname"]} {k["release"]} {k["version"]} | `{cmd}` | {irq} | {pre} |')


def main(argv):
    readme = "--readme" in argv
    runs = load_runs([a for a in argv if a != "--readme"])
    if not runs:
        sys.exit("no results/*.json yet: run scripts/target/compare-run.sh on the Pi, then scripts/fetch-results.sh")
    if readme:
        print("### Same Pi, Two Kernels: loop timing on QNX and PREEMPT_RT\n")
    results_table(runs)
    print()
    if readme:
        print("#### Configuration of every run\n")
    config_table(runs)


if __name__ == "__main__":
    main(sys.argv[1:])
