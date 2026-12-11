#!/usr/bin/env python3
"""Summarise the advisor's detection trials (scripts/target/detect-trials.sh).

    python3 tools/detect_trials.py results/detect-<os>-<servo>-<time>.log
    (reads the .csv recording beside it)

Clean phase (no hand): every alarm raised is a false alarm. The worst lag in
it (the loop's reference minus the measured angle, outputs on; signed, as the
onset test is: on the real joint the reading runs high under current, so a
joint ahead of its reference is not counted) is the onset threshold: in a trial, the obstruction starts at the first sample where
the joint lags its reference by more than anything seen in normal running, for
at least 20 ms. So onset comes from the recording, not from the advisor.

Per trial: onset; the advisor's first alarm after the move (kind, time from
onset); its first advice and loopd's answer; whether the joint held (the
setpoint loopd took for the HOLD, and how far the joint moved in the second
after the hand let go, before the operator's next setpoint).
A trial with no onset (the hand missed the joint) is listed and left out of
the detection count.
"""
import csv
import json
import statistics
import sys

SUSTAIN_NS = 20_000_000


def load(log_path):
    meta, marks, adv, advise, rec = {}, {}, [], None, ""
    section = None
    for line in open(log_path):
        line = line.rstrip("\n")
        if line.startswith("== "):
            section = line[3:]
            continue
        if section is None:
            if line.startswith("mark "):
                _, name, t = line.split()
                marks[name] = int(t)
            elif line and not line.startswith("#"):
                k, _, v = line.partition(" ")
                meta[k] = v
        elif section == "jointrec" and line.startswith("jointrec:"):
            rec = line[len("jointrec: "):]
        elif section == "advisor" and line.startswith("{"):
            adv.append(json.loads(line))
        elif section == "advise" and line.startswith("{"):
            advise = json.loads(line)
    rows = []
    with open(log_path[:-4] + ".csv") as f:
        for r in csv.DictReader(f):
            rows.append({"t": int(r["t_ns"]), "pos": int(r["pos_mdeg"]),
                         "cur": int(r["current_ma"]) if r["current_ma"] else None,
                         "ref": int(r["ref_mdeg"]), "sp": int(r["setpoint_mdeg"]), "oe": int(r["oe_safe"])})
    meta["recorder"] = rec
    return meta, marks, adv, advise, rows


def between(rows, a, b):
    return [r for r in rows if a <= r["t"] < b]


def main(log_path):
    meta, marks, adv, advise, rows = load(log_path)
    if not rows:
        sys.exit("detect_trials: empty recording")
    clean = [r for r in between(rows, marks["clean_start"], marks["clean_end"]) if r["oe"] == 0]
    thr = max(r["ref"] - r["pos"] for r in clean)
    raised = [e for e in adv if e.get("event") == "raised"]
    advice = [e for e in adv if e.get("event") == "advice"]
    false_clean = [e for e in raised if marks["clean_start"] <= e["t_ns"] < marks["clean_end"]]
    span = (marks["clean_end"] - marks["clean_start"]) / 1e9

    gaps = sorted(b["t"] - a["t"] for a, b in zip(rows, rows[1:]))
    print(f"os {meta.get('os')}, servo {meta.get('servo')}; recorder: {meta.get('recorder')}; "
          f"time between recorded samples: median {gaps[len(gaps) // 2] / 1e6:.2f} ms, p99 {gaps[int(0.99 * len(gaps))] / 1e6:.2f} ms")
    print(f"clean phase: {span:.0f} s, {len(clean):,} samples with outputs on; worst lag "
          f"{thr / 1000:.1f} deg (the onset threshold); false alarms: {len(false_clean)}"
          + "".join(f"\n  false alarm: {e['alarm']} at {(e['t_ns'] - marks['clean_start']) / 1e9:.1f} s, "
                    f"pos {e['pos_deg']} deg, {e['current_ma']} mA" for e in false_clean))

    n = int(meta.get("trials", 0))
    print("\n| Trial | Onset (from move) | Alarm | Time to detect | Advice (loopd) | Setpoint after | Moved after let-go |")
    print("|---:|---:|---|---:|---|---:|---:|")
    ttd, detected, valid, early = [], 0, 0, 0
    for i in range(1, n + 1):
        m0, m1 = marks.get(f"move_{i}"), marks.get(f"release_{i}")
        if m0 is None or m1 is None:
            continue
        w = between(rows, m0, m1)
        onset, run_start = None, None
        for r in w:
            if r["oe"] == 0 and r["ref"] - r["pos"] > thr:
                run_start = run_start or r["t"]
                if r["t"] - run_start >= SUSTAIN_NS:
                    onset = run_start
                    break
            else:
                run_start = None
        al = next((e for e in raised if m0 <= e["t_ns"] < m1), None)
        ad = next((e for e in advice if m0 <= e["t_ns"] < m1), None)
        sp_after = None
        if ad:
            after = [r for r in rows if ad["t_ns"] + 50_000_000 <= r["t"] < m1]
            sp_after = after[0]["sp"] if after else None
        let_go = between(rows, m1, m1 + 900_000_000)
        moved = (max(r["pos"] for r in let_go) - min(r["pos"] for r in let_go)) / 1000 if let_go else None
        if onset is None:
            print(f"| {i} | none (no obstruction seen) | {al['alarm'] if al else '-'} | - | "
                  f"{(ad['sent'] + ' (' + ad['loopd'] + ')') if ad else '-'} | - | - |")
            continue
        valid += 1
        t_det = None
        if al:
            detected += 1
            t_det = (al["t_ns"] - onset) / 1e6
            ttd.append(t_det)
            early += t_det < 0
        print(f"| {i} | {(onset - m0) / 1e6:.0f} ms | {al['alarm'] if al else 'none'} | "
              f"{f'{t_det:.0f} ms' if t_det is not None else 'missed'} | "
              f"{(ad['sent'] + ' (' + ad['loopd'] + ')') if ad else '-'} | "
              f"{f'{sp_after / 1000:.1f} deg' if sp_after is not None else '-'} | "
              f"{f'{moved:.1f} deg' if moved is not None else '-'} |")
    print(f"\ndetected {detected} of {valid} obstructions ({n - valid} trial(s) with no obstruction seen)")
    if ttd:
        print(f"time to detect from onset: median {statistics.median(ttd):.0f} ms, "
              f"min {min(ttd):.0f} ms, max {max(ttd):.0f} ms" + (f"; {early} before the onset threshold" if early else ""))
    if advise:
        print(f"loopd advise counters at the end: {json.dumps(advise)}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
