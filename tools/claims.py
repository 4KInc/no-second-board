#!/usr/bin/env python3
"""Every number the README and docs/llm.md state, recomputed from its results file.

    python3 tools/claims.py           check: exit 1 if any claim's text is not in its document
    python3 tools/claims.py --map     print the claim -> evidence map (docs/evidence.md)

Each claim is the exact text a document must contain, built from the results
file, so a document that drifts from its data (or data that is replaced)
fails `make test-host`. Claims with no results file behind them are listed in
UNBACKED with where the number was recorded; they are not checked.
"""
import json
import math
import statistics
import sys

R = "results/"


def load(f):
    with open(R + f) as h:
        return json.load(h)


def timing_row(label, load_text, f):
    r = load(f)
    w, c = r["wake_us"], r["window"]
    share = 100 * w["max_bucket"] / r.get("period_us", 2000)
    return (f"| {label} | {load_text} | {c['missed']} | {w['p50']} us | {w['p99']} us | {w['p99_9']} us "
            f"| {w['max_bucket']} us | {share:.1f}% |")


def faults(f, target, kind):
    return [x for x in load(f)["faults"] if x.get("target") == target and x.get("fault") == kind]


def med_max(vals):
    return f"{statistics.median(vals):.1f} / {max(vals):.1f}"


def containment(f):
    return load(f)["windows"]


def probe(f):
    return next(e for e in load(f)["advisor_log"] if e["event"] == "probe")["attempts"]


def jsonl(f):
    with open(R + f) as h:
        return [json.loads(l) for l in h if l.strip()]


FAULTS = "faults-qnx-fake-20261206-223156.json"
CONT_A = "containment-qnx-20261206-200901.json"
CONT_A2 = "containment-qnx-20261206-214717.json"
CONT_E = "containment-qnx-explainer-20261206-214038.json"
EVAL = "explainer-eval-qnx-20261206-212248.jsonl"
BENCH = "llm-bench-qnx-20261206-205643.json"
LLM = ["qnx-llm-20261206-204522.json", "qnx-llm-20261206-205050.json", "qnx-llm-20261206-210046.json"]
LLM_LOAD = "a language model generating on cores 0-2"
IDLE = "qnx-idle-20261206-215958.json"
MEM = "qnx-mem-20261206-221035.json"
LOAD = ["qnx-load-20261206-221553.json", "qnx-load-20261206-222112.json"]
ISO = "qnx-isolated-load-20261206-222631.json"
TIMING = [IDLE, "qnx-disk-20261206-220516.json", MEM] + LOAD + [ISO] + LLM

# (document, claim, results file(s), text the document must contain)
CLAIMS = []


def claim(doc, what, files, text):
    CLAIMS.append((doc, what, files if isinstance(files, list) else [files], text))


# --- README: QNX timing table
for label, load_text, f in [
    ("idle", "none", IDLE),
    ("disk", "SD-card writer only", "qnx-disk-20261206-220516.json"),
    ("mem", "memory threads only", MEM),
    ("load, run 1", "memory + disk", LOAD[0]),
    ("load, run 2", "memory + disk", LOAD[1]),
    ("load kept off core 3 (`qnx-isolated`)", "memory + disk", ISO),
] + [(f"llm, run {i + 1}", LLM_LOAD, f) for i, f in enumerate(LLM)]:
    claim("README.md", f"timing: {label}", f, timing_row(label, load_text, f))
worst_load = max(load(f)["wake_us"]["max_bucket"] for f in LOAD)
claim("README.md", "worst wake-up under full load is about a tenth of the period", LOAD,
      "Under full load the worst wake-up uses about a tenth of the 2 ms period" if 0.09 < worst_load / 2000 < 0.11 else "(no longer about a tenth)")
total = sum(load(f)["window"]["cycles"] for f in TIMING)
claim("README.md", "cycles in the timing table, no missed deadline", TIMING,
      f"No missed deadline in any run (about {total / 1e6:.2f} million cycles in all)" if all(load(f)["window"]["missed"] == 0 for f in TIMING) else "(missed)")
llm_max = [load(f)["wake_us"]["max_bucket"] for f in LLM]
syn_max = [load(f)["wake_us"]["max_bucket"] for f in [MEM] + LOAD + [ISO]]
claim("README.md", "model is a gentler load than the memory threads", LLM + [MEM] + LOAD + [ISO],
      f"(worst {min(llm_max)}-{max(llm_max)} us against {min(syn_max)}-{max(syn_max)} us)" if max(llm_max) < min(syn_max) else "(not gentler)")
claim("README.md", "llm windows: no missed cycle", LLM,
      "the loop missed nothing in three 300 s windows" if all(load(f)["window"]["missed"] == 0 for f in LLM) else "(missed)")

# --- README: fault campaign table (same rows as tools/faults.py)
for target, kind, safe in [("jointd", "crash", None), ("jointd", "freeze", "loop requested safe"),
                           ("i2c-dwc-rpi5", "crash", None), ("i2c-dwc-rpi5", "freeze", None),
                           ("rpi_gpio", "crash", None), ("ai_advisor", "crash", None), ("ai_advisor", "freeze", None)]:
    fs = faults(FAULTS, target, kind)
    n, trips = len(fs), sum(1 for x in fs if x["tripped"])
    cut = f"{trips} of {n}" + (f" ({safe})" if trips else "")
    tts = med_max([x["time_to_safe_ms"] for x in fs]) if trips else "-"
    claim("README.md", f"fault: {target} {kind}", FAULTS,
          f"| {target} {kind} | {n} | {sum(x['missed'] for x in fs)} | {cut} | {tts} | "
          f"{med_max([x['recovery_ms'] for x in fs])} | 0 |")
k = faults(FAULTS, "control_loop", "kill")
claim("README.md", "fault: control_loop kill", FAULTS,
      f"| control_loop kill | {len(k)} | n/a (the loop itself was killed) | {sum(x['tripped'] for x in k)} of {len(k)} "
      f"(heartbeat lost) | {med_max([x['time_to_safe_ms'] for x in k])} | {med_max([x['recovery_ms'] for x in k])} | 0 |")
claim("README.md", "watchdog cut within the worst kill time", FAULTS,
      f"cut the outputs within {max(x['time_to_safe_ms'] for x in k):.1f} ms every time")
survived = [x for x in load(FAULTS)["faults"] if x.get("target") != "control_loop"]
claim("README.md", "no deadline missed in the faults the loop survived", FAULTS,
      f"The loop missed no deadline in any of the {len(survived)} faults it survived" if sum(x["missed"] for x in survived) == 0 else "(missed)")
adv = [x for x in load(FAULTS)["faults"] if x.get("target") == "ai_advisor"]
d, c = sum(x["degraded"] for x in adv), sum(x["cycles_across"] for x in adv)
claim("README.md", "degraded cycles during advisor faults", FAULTS,
      f"across the {len(adv)} advisor faults the rate is the same ({d} of {c:,} cycles, {100 * d / c:.1f}%), though a single fault saw up to {max(x['degraded'] for x in adv)}")
iw = load(IDLE)["window"]
claim("README.md", "background rate of degraded cycles", IDLE, f"({iw['degraded']:,} of {iw['cycles']:,} in `results/{IDLE}`)")
sb = [e for e in load(FAULTS).get("advisor_log", []) if e.get("event") == "sandbox"]
claim("README.md", "advisor sandboxed at every start in the campaign", FAULTS,
      f"came back sandboxed every time ({sum(1 for e in sb if e['ok'])} of {len(sb)} starts")
claim("docs/llm.md", "model gentler than the memory load, same configuration", [MEM] + LOAD + LLM,
      f"`qnx-mem` max {load(MEM)['wake_us']['max_bucket']} us, `qnx-load` {min(load(f)['wake_us']['max_bucket'] for f in LOAD)}-{max(load(f)['wake_us']['max_bucket'] for f in LOAD)} us, against {min(llm_max)}-{max(llm_max)} us here")

SOAK = "qnx-soak-20261206-223550.json"
sk = load(SOAK)
th = sk["thermal"]
claim("README.md", "8-hour soak", SOAK,
      f"0 missed in {sk['window']['cycles']:,} cycles; p99 {sk['wake_us']['p99']} us, p99.99 {sk['wake_us']['p99_99']} us, "
      f"worst {sk['wake_us']['max_bucket']} us ({100 * sk['wake_us']['max_bucket'] / sk['period_us']:.1f}% of the period), "
      f"at {th['arm_mhz_start']} MHz throughout, {th['temp_c_start']:.1f}-{th['temp_c_end']:.1f} °C, no throttling"
      if sk["window"]["missed"] == 0 and th["arm_mhz_end"] == th["arm_mhz_start"] and th["throttled_new"] == "0x0" else "(soak changed)")
claim("README.md", "soak worst is above every 300 s window", [SOAK] + TIMING,
      "The worst case is higher than in any 300 s window" if sk["wake_us"]["max_bucket"] > max(load(f)["wake_us"]["max_bucket"] for f in TIMING) else "(not higher)")

sys.path.insert(0, "tools")
import e2  # noqa: E402
E2_CAP, E2_RUN = "e2-qnx-fake-20261207-190015.vcd.gz", "faults-qnx-fake-20261207-190015.json"
e2rows, e2s = e2.analyze(R + E2_CAP, R + E2_RUN)
claim("README.md", "outside the OS: trips, time to safe, cycle gaps", [E2_CAP, E2_RUN],
      f"{e2s['faults']} faults: outputs cut in exactly the {e2s['trips']} the Pi logged, time to safe within "
      f"{math.ceil(e2s['max_diff_us'] - 1e-6)} us of the Pi's own figure; at most {e2s['survived_max_gap_ms']:.2f} ms between loop cycles "
      f"in the {e2s['survived']} faults the loop survived" if e2s["trips_agree"] else "(trips disagree)")
for tg, fl, label in [("jointd", "freeze", "joint-driver freeze"), ("control_loop", "kill", "loop kill")]:
    ext = [r["ext_time_to_safe_ms"] for r in e2rows if r["target"] == tg and r["fault"] == fl]
    claim("README.md", f"outside the OS: {label}", [E2_CAP, E2_RUN],
          f"{label} {statistics.median(ext):.3f} / {max(ext):.3f} ms")
claim("README.md", "outside the OS: clock fit", [E2_CAP, E2_RUN],
      f"runs {e2s['ppm']:.1f} ppm against the Pi's; after a straight-line fit every marker edge lies within {e2s['marker_resid_us']:.0f} us")

# --- docs/llm.md: token rate, explainer evaluation, explainer containment
bench = load(BENCH)
for b in bench:
    kind = "prompt" if b["n_prompt"] else "generation"
    claim("docs/llm.md", f"token rate: {kind}, depth {b['n_depth']}", BENCH, f"{b['avg_ts']:.2f}")
ev = jsonl(EVAL)
claim("docs/llm.md", "explainer eval: answers", EVAL, f"| {ev[0]['scenario']} | {ev[0]['question']} | {ev[0]['answer']} |")
for e in ev:
    claim("docs/llm.md", f"explainer eval: {e['scenario']} / {e['question']}", EVAL, f"| {e['scenario']} | {e['question']} | {e['answer']} |")
claim("docs/llm.md", "explainer eval: no number outside the facts", EVAL,
      "No answer contained a number that is not in its facts" if all(not e["numbers_not_in_facts"] for e in ev) else "(numbers)")
secs = [e["seconds"] for e in ev]
claim("docs/llm.md", "explainer eval: time per answer", EVAL, f"Each answer took {min(secs):.1f}-{max(secs):.1f} s")
w = containment(CONT_E)
spin = next(e for e in load(CONT_E)["advisor_log"] if e["event"] == "spin")
for name, label in [("baseline-1", "baseline-1 (explainer answering)"),
                    ("crash", "crash (SIGSEGV, restarted; the window includes the 16 s reload)"),
                    ("freeze", "freeze (SIGSTOP 45 s)"),
                    ("spin", f"spin (FIFO 63 on core 3 for {spin['seconds']:.0f} s, {100 * spin['cpu_share']:.1f}% CPU)"),
                    ("probe", "probe"), ("baseline-2", "baseline-2")]:
    v = w[name]
    claim("docs/llm.md", f"explainer containment: {name}", CONT_E,
          f"| {label} | {v['window']['cycles']:,} | {v['window']['missed']} | {v['window']['trips']} | "
          f"{v['wake_us']['p99']} us | {v['wake_us']['max_bucket']} us |")
pe = probe(CONT_E)
claim("docs/llm.md", "explainer probe: advise HOLD refused", CONT_E, f"**advise `HOLD` `{pe['loopd write advise HOLD']}`**")
claim("docs/llm.md", "explainer probe: fork", CONT_E, f"`fork` `{pe['fork']}`")
claim("docs/llm.md", "explainer probe: 2048 MB", CONT_E, f"2048 MB `{pe['allocate 2048 MB']}`")
a2 = containment(CONT_A2)
claim("docs/llm.md", "advisor containment re-run", CONT_A2,
      f"PASS, p99 {a2['baseline-1']['wake_us']['p99']} us in all six windows"
      if len({v['wake_us']['p99'] for v in a2.values()}) == 1 and all(v['window']['missed'] == 0 for v in a2.values()) else "(changed)")

# Stated, with no results file behind them (where each was recorded):
UNBACKED = [
    ("README.md", "reading vcgencmd during the window raised the idle worst wake-up from 24-29 us to 50-53 us",
     "commit 1152a06 message only; the runs were not kept"),
]


def main():
    docs = {}
    bad = 0
    for doc, what, files, text in CLAIMS:
        docs.setdefault(doc, open(doc).read())
        if text not in docs[doc]:
            print(f"MISMATCH {doc}: {what}\n  expected: {text}\n  from: {', '.join(files)}")
            bad += 1
    if "--map" in sys.argv:
        print("| Document | Claim | Results file | Checked text |\n|---|---|---|---|")
        for doc, what, files, text in CLAIMS:
            print(f"| {doc} | {what} | {', '.join(f'`{f}`' for f in files)} | `{text.replace('|', '/').strip(' /')[:90]}` |")
        return 1 if bad else 0
    for doc, what, where in UNBACKED:
        print(f"unbacked {doc}: {what} ({where})")
    print(f"claims: {len(CLAIMS) - bad} of {len(CLAIMS)} match their results files; {len(UNBACKED)} stated without one")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
