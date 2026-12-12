#!/usr/bin/env python3
"""Containment test results (results/containment-*.json) -> verdict and table.

    python3 tools/containment.py results/containment-qnx-....json

Pass: 0 missed cycles and 0 trips in every window, and each window's p99 no
worse than the worse baseline plus the baselines' own difference (at least
2 us), the run-to-run noise. Also lists the sandbox, the runaway's CPU share
and placement, and the exact result of every attempt the probe made.
"""
import json
import sys


def verdict(r):
    """(worse baseline p99, noise, p99 limit, {window: pass?}) by the rule above."""
    w = r["windows"]
    b = [w["baseline-1"]["wake_us"]["p99"], w["baseline-2"]["wake_us"]["p99"]]
    noise = max(2, abs(b[0] - b[1]))
    limit = max(b) + noise
    ok = {k: v["window"]["missed"] == 0 and v["window"]["trips"] == 0 and v["wake_us"]["p99"] <= limit for k, v in w.items()}
    return max(b), noise, limit, ok


def probe_attempts(r):
    """The probe's attempts (without its own 'scheduling restored' note) and those refused with an error."""
    e = next((e for e in r["advisor_log"] if e.get("event") == "probe"), None)
    attempts = {k: v for k, v in (e["attempts"] if e else {}).items() if k != "scheduling restored"}
    return attempts, [k for k, v in attempts.items() if v.startswith("E")]


def main(path):
    r = json.load(open(path))
    w = r["windows"]
    worst, noise, limit, oks = verdict(r)
    print(f"**{r['os']} {r['kernel'].split()[0]}**, {r.get('target', 'advisor')}, {r['window_s']} s windows, `{path}`\n")
    print(f"p99 limit: worse baseline {worst} us + noise {noise} us = {limit} us\n")
    print("| Window | Cycles | Missed | Trips | p50 us | p99 us | p99.9 us | Max us | Verdict |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---|")
    ok_all = True
    for k, v in w.items():
        wu = v["wake_us"]
        c = v["window"]
        ok = oks[k]
        ok_all &= ok
        print(f"| {k} | {c['cycles']} | {c['missed']} | {c['trips']} | {wu['p50']} | {wu['p99']} | {wu['p99_9']} "
              f"| {wu['max_bucket']} | {'pass' if ok else 'FAIL'} |")
    print(f"\n**Overall: {'PASS' if ok_all else 'FAIL'}**\n")
    for e in r["advisor_log"]:
        if e["event"] == "sandbox":
            print("Sandbox:")
            for line in e["report"]:
                print(f"- {line}")
            print()
            break
    for e in r["advisor_log"]:
        if e["event"] == "spin":
            got = f" (highest it got: FIFO {e['fifo_got']})" if "fifo_got" in e else ""
            print(f"Runaway: asked for FIFO 63 -> {e['asked_fifo_63']}{got}, core 3 -> {e['asked_core_3']}; ran at "
                  f"{e['ran_at']} for {e['seconds']} s, CPU share {e['cpu_share']:.3f}; restored to {e['restored']}\n")
        if e["event"] == "probe":
            print("Probe (from inside the sandbox):")
            for k, v in e["attempts"].items():
                print(f"- {k}: {v}")
            print()


if __name__ == "__main__":
    main(sys.argv[1])
