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


def analyse(log_path):
    """Everything main() prints, as data (tools/claims.py checks the README against it)."""
    meta, marks, adv, advise, rows = load(log_path)
    if not rows:
        sys.exit("detect_trials: empty recording")
    clean = [r for r in between(rows, marks["clean_start"], marks["clean_end"]) if r["oe"] == 0]
    thr = max(r["ref"] - r["pos"] for r in clean)
    raised = [e for e in adv if e.get("event") == "raised"]
    advice = [e for e in adv if e.get("event") == "advice"]
    gaps = sorted(b["t"] - a["t"] for a, b in zip(rows, rows[1:]))
    res = {
        "meta": meta, "advise": advise, "thr_mdeg": thr, "clean_samples": len(clean),
        "clean_s": (marks["clean_end"] - marks["clean_start"]) / 1e9,
        "false_alarms": [e for e in raised if marks["clean_start"] <= e["t_ns"] < marks["clean_end"]],
        "clean_start": marks["clean_start"],
        "gap_median_ms": gaps[len(gaps) // 2] / 1e6, "gap_p99_ms": gaps[int(0.99 * len(gaps))] / 1e6,
        "refused": [e for e in advice if e.get("loopd") != "ok"],
        "trials": [],
    }
    for i in range(1, int(meta.get("trials", 0)) + 1):
        m0, m1 = marks.get(f"move_{i}"), marks.get(f"release_{i}")
        if m0 is None or m1 is None:
            continue
        onset, run_start = None, None
        for r in between(rows, m0, m1):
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
        res["trials"].append({
            "n": i, "onset_ms": (onset - m0) / 1e6 if onset is not None else None,
            "alarm": al["alarm"] if al else None, "advice": ad["sent"] if ad else None,
            "loopd": ad["loopd"] if ad else None,
            "t_det_ms": (al["t_ns"] - onset) / 1e6 if al and onset is not None else None,
            "sp_after_mdeg": sp_after,
            "moved_deg": (max(r["pos"] for r in let_go) - min(r["pos"] for r in let_go)) / 1000 if let_go else None,
        })
    return res


def main(log_path):
    a = analyse(log_path)
    meta, thr = a["meta"], a["thr_mdeg"]
    print(f"os {meta.get('os')}, servo {meta.get('servo')}; recorder: {meta.get('recorder')}; "
          f"time between recorded samples: median {a['gap_median_ms']:.2f} ms, p99 {a['gap_p99_ms']:.2f} ms")
    print(f"clean phase: {a['clean_s']:.0f} s, {a['clean_samples']:,} samples with outputs on; worst lag "
          f"{thr / 1000:.1f} deg (the onset threshold); false alarms: {len(a['false_alarms'])}"
          + "".join(f"\n  false alarm: {e['alarm']} at {(e['t_ns'] - a['clean_start']) / 1e9:.1f} s, "
                    f"pos {e['pos_deg']} deg, {e['current_ma']} mA" for e in a["false_alarms"]))
    print("\n| Trial | Onset (from move) | Alarm | Time to detect | Advice (loopd) | Setpoint after | Moved after let-go |")
    print("|---:|---:|---|---:|---|---:|---:|")
    ttd = []
    for t in a["trials"]:
        adv = f"{t['advice']} ({t['loopd']})" if t["advice"] else "-"
        if t["onset_ms"] is None:
            print(f"| {t['n']} | none (no obstruction seen) | {t['alarm'] or '-'} | - | {adv} | - | - |")
            continue
        if t["t_det_ms"] is not None:
            ttd.append(t["t_det_ms"])
        sp = f"{t['sp_after_mdeg'] / 1000:.1f} deg" if t["sp_after_mdeg"] is not None else "-"
        mv = f"{t['moved_deg']:.1f} deg" if t["moved_deg"] is not None else "-"
        det = f"{t['t_det_ms']:.0f} ms" if t["t_det_ms"] is not None else "missed"
        print(f"| {t['n']} | {t['onset_ms']:.0f} ms | {t['alarm'] or 'none'} | {det} | {adv} | {sp} | {mv} |")
    valid = [t for t in a["trials"] if t["onset_ms"] is not None]
    print(f"\ndetected {len(ttd)} of {len(valid)} obstructions ({len(a['trials']) - len(valid)} trial(s) with no obstruction seen)")
    if ttd:
        early = sum(x < 0 for x in ttd)
        print(f"time to detect from onset: median {statistics.median(ttd):.0f} ms, "
              f"min {min(ttd):.0f} ms, max {max(ttd):.0f} ms" + (f"; {early} before the onset threshold" if early else ""))
    if a["advise"]:
        print(f"loopd advise counters at the end: {json.dumps(a['advise'])}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
