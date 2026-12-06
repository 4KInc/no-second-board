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


FAULTS = "faults-qnx-fake-20261206-201717.json"
CONT_A = "containment-qnx-20261206-200901.json"
CONT_A2 = "containment-qnx-20261206-214717.json"
CONT_E = "containment-qnx-explainer-20261206-214038.json"
EVAL = "explainer-eval-qnx-20261206-212248.jsonl"
BENCH = "llm-bench-qnx-20261206-205643.json"
LLM = ["qnx-llm-20261206-204522.json", "qnx-llm-20261206-205050.json", "qnx-llm-20261206-210046.json"]
LLM_LOAD = "a language model generating on cores 0-2"

# (document, claim, results file(s), text the document must contain)
CLAIMS = []


def claim(doc, what, files, text):
    CLAIMS.append((doc, what, files if isinstance(files, list) else [files], text))


# --- README: QNX timing table
for label, load_text, f in [
    ("idle", "none", "qnx-idle-20261206-174042.json"),
    ("disk", "SD-card writer only", "qnx-disk-20261206-180852.json"),
    ("mem", "memory threads only", "qnx-mem-20261206-180745.json"),
    ("load, run 1", "memory + disk", "qnx-load-20261206-174149.json"),
    ("load, run 2", "memory + disk", "qnx-load-20261206-175403.json"),
    ("load kept off core 3 (`qnx-isolated`)", "memory + disk", "qnx-isolated-load-20261206-175511.json"),
] + [(f"llm, run {i + 1} (300 s, priority 80)", LLM_LOAD, f) for i, f in enumerate(LLM)]:
    claim("README.md", f"timing: {label}", f, timing_row(label, load_text, f))
worst_load = max(load(f)["wake_us"]["max_bucket"] for f in ["qnx-load-20261206-174149.json", "qnx-load-20261206-175403.json"])
claim("README.md", "worst wake-up under full load is about a sixth of the period",
      ["qnx-load-20261206-174149.json", "qnx-load-20261206-175403.json"],
      "Under full load the worst wake-up uses about a sixth of the 2 ms period" if 1 / 7 < worst_load / 2000 < 1 / 6 + 0.01 else "(no longer about a sixth)")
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
adv = [x["degraded"] for x in load(FAULTS)["faults"] if x.get("target") == "ai_advisor"]
claim("README.md", "degraded cycles during advisor faults", FAULTS, f"the counts ({min(adv)}-{max(adv)} per fault)")
b1 = containment(CONT_A)["baseline-1"]["window"]
claim("README.md", "background rate of degraded cycles", CONT_A, f"{b1['degraded']} of {b1['cycles']:,} in `results/{CONT_A}`")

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
    ("README.md", "the advisor came back sandboxed every time (21 of 21 starts)",
     "commit 4c69f6c message, counted from the advisor's log on the Pi, which was not kept; "
     "fault-campaign.sh now saves those log lines in its results file"),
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
