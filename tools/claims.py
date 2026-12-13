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
import re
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


def no_semicolons(text):
    """The README is written without semicolons: "; x" reads ", x" inside brackets and ". X" elsewhere."""
    out, depth, i = [], 0, 0
    while i < len(text):
        ch = text[i]
        depth += (ch == "(") - (ch == ")")
        if ch == ";" and i + 2 < len(text) and text[i + 1] == " " and not text[i + 2].isspace():
            nxt = text[i + 2]
            if depth > 0:
                out.append(", " + nxt)
            else:
                out.append(". " + (nxt.upper() if nxt.islower() else nxt))
            depth += (nxt == "(") - (nxt == ")")
            i += 3
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def claim(doc, what, files, text):
    if doc == "README.md":
        text = no_semicolons(text)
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
    claim("docs/comparison.md", f"timing: {label}", f, timing_row(label, load_text, f))
worst_load = max(load(f)["wake_us"]["max_bucket"] for f in LOAD)
claim("docs/comparison.md", "worst wake-up under full load is about a tenth of the period", LOAD,
      "Under full load the worst wake-up uses about a tenth of the 2 ms period" if 0.09 < worst_load / 2000 < 0.11 else "(no longer about a tenth)")
total = sum(load(f)["window"]["cycles"] for f in TIMING)
claim("docs/comparison.md", "cycles in the timing table, no missed deadline", TIMING,
      f"No missed deadline in any run (about {total / 1e6:.2f} million cycles in all)" if all(load(f)["window"]["missed"] == 0 for f in TIMING) else "(missed)")
llm_max = [load(f)["wake_us"]["max_bucket"] for f in LLM]
syn_max = [load(f)["wake_us"]["max_bucket"] for f in [MEM] + LOAD + [ISO]]
claim("docs/comparison.md", "model is a gentler load than the memory threads", LLM + [MEM] + LOAD + [ISO],
      f"(worst {min(llm_max)}-{max(llm_max)} us against {min(syn_max)}-{max(syn_max)} us)" if max(llm_max) < min(syn_max) else "(not gentler)")
claim("docs/comparison.md", "llm windows: no missed cycle", LLM,
      "the loop missed nothing in three 300 s windows" if all(load(f)["window"]["missed"] == 0 for f in LLM) else "(missed)")

# --- README: fault campaign table (same rows as tools/faults.py)
for target, kind, safe in [("jointd", "crash", None), ("jointd", "freeze", "loop requested safe"),
                           ("i2c-dwc-rpi5", "crash", None), ("i2c-dwc-rpi5", "freeze", None),
                           ("rpi_gpio", "crash", None), ("ai_advisor", "crash", None), ("ai_advisor", "freeze", None)]:
    fs = faults(FAULTS, target, kind)
    n, trips = len(fs), sum(1 for x in fs if x["tripped"])
    cut = f"{trips} of {n}" + (f" ({safe})" if trips else "")
    tts = med_max([x["time_to_safe_ms"] for x in fs]) if trips else "-"
    claim("docs/faults-fake-servo.md", f"fault: {target} {kind}", FAULTS,
          f"| {target} {kind} | {n} | {sum(x['missed'] for x in fs)} | {cut} | {tts} | "
          f"{med_max([x['recovery_ms'] for x in fs])} | 0 |")
k = faults(FAULTS, "control_loop", "kill")
claim("docs/faults-fake-servo.md", "fault: control_loop kill", FAULTS,
      f"| control_loop kill | {len(k)} | n/a (the loop itself was killed) | {sum(x['tripped'] for x in k)} of {len(k)} "
      f"(heartbeat lost) | {med_max([x['time_to_safe_ms'] for x in k])} | {med_max([x['recovery_ms'] for x in k])} | 0 |")
claim("docs/faults-fake-servo.md", "watchdog cut within the worst kill time", FAULTS,
      f"cut the outputs within {max(x['time_to_safe_ms'] for x in k):.1f} ms every time")
survived = [x for x in load(FAULTS)["faults"] if x.get("target") != "control_loop"]
claim("docs/faults-fake-servo.md", "no deadline missed in the faults the loop survived", FAULTS,
      f"The loop missed no deadline in any of the {len(survived)} faults it survived" if sum(x["missed"] for x in survived) == 0 else "(missed)")
adv = [x for x in load(FAULTS)["faults"] if x.get("target") == "ai_advisor"]
d, c = sum(x["degraded"] for x in adv), sum(x["cycles_across"] for x in adv)
claim("docs/faults-fake-servo.md", "degraded cycles during advisor faults", FAULTS,
      f"across the {len(adv)} advisor faults the rate is the same ({d} of {c:,} cycles, {100 * d / c:.1f}%), though a single fault saw up to {max(x['degraded'] for x in adv)}")
iw = load(IDLE)["window"]
claim("docs/faults-fake-servo.md", "background rate of degraded cycles", IDLE, f"({iw['degraded']:,} of {iw['cycles']:,} in `results/{IDLE}`)")
sb = [e for e in load(FAULTS).get("advisor_log", []) if e.get("event") == "sandbox"]
claim("docs/faults-fake-servo.md", "advisor sandboxed at every start in the campaign", FAULTS,
      f"came back sandboxed every time ({sum(1 for e in sb if e['ok'])} of {len(sb)} starts")
claim("docs/llm.md", "model gentler than the memory load, same configuration", [MEM] + LOAD + LLM,
      f"`qnx-mem` max {load(MEM)['wake_us']['max_bucket']} us, `qnx-load` {min(load(f)['wake_us']['max_bucket'] for f in LOAD)}-{max(load(f)['wake_us']['max_bucket'] for f in LOAD)} us, against {min(llm_max)}-{max(llm_max)} us here")

SOAK = "qnx-soak-20261206-223550.json"
sk = load(SOAK)
th = sk["thermal"]
claim("docs/comparison.md", "8-hour soak", SOAK,
      f"0 missed in {sk['window']['cycles']:,} cycles; p99 {sk['wake_us']['p99']} us, p99.99 {sk['wake_us']['p99_99']} us, "
      f"worst {sk['wake_us']['max_bucket']} us ({100 * sk['wake_us']['max_bucket'] / sk['period_us']:.1f}% of the period), "
      f"at {th['arm_mhz_start']} MHz throughout, {th['temp_c_start']:.1f}-{th['temp_c_end']:.1f} °C, no throttling"
      if sk["window"]["missed"] == 0 and th["arm_mhz_end"] == th["arm_mhz_start"] and th["throttled_new"] == "0x0" else "(soak changed)")
claim("docs/comparison.md", "soak worst is above every 300 s window", [SOAK] + TIMING,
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
    claim("docs/faults-fake-servo.md", f"outside the OS: {label}", [E2_CAP, E2_RUN],
          f"{label} {statistics.median(ext):.3f} / {max(ext):.3f} ms")
claim("docs/faults-fake-servo.md", "outside the OS: clock fit", [E2_CAP, E2_RUN],
      f"runs {e2s['ppm']:.1f} ppm against the Pi's; after a straight-line fit every marker edge lies within {e2s['marker_resid_us']:.0f} us")

# --- README: outside the OS, real joint (fourth channel: the servo pulse)
E2R_CAP, E2R_RUN = "e2-qnx-real-20261211-163713.vcd.gz", "faults-qnx-real-20261211-163713.json"
e2r, e2rs = e2.analyze(R + E2R_CAP, R + E2R_RUN)
claim("README.md", "outside the OS, real joint: trips, time to safe, cycle gaps", [E2R_CAP, E2R_RUN],
      f"{e2rs['faults']} faults: outputs cut in exactly the {e2rs['trips']} the Pi logged, time to safe within "
      f"{math.ceil(e2rs['max_diff_us'] - 1e-6)} us of the Pi's own figure; at most {e2rs['survived_max_gap_ms']:.2f} ms between loop cycles "
      f"in the {e2rs['survived']} faults the loop survived" if e2rs["trips_agree"] else "(trips disagree)")
parts = []
for tg, fl, label in [("jointd", "freeze", "joint-driver freeze"), ("control_loop", "kill", "loop kill")]:
    ext = [r["ext_time_to_safe_ms"] for r in e2r if r["target"] == tg and r["fault"] == fl]
    parts.append(f"{label} {statistics.median(ext):.3f} / {max(ext):.3f} ms")
claim("README.md", "outside the OS, real joint: time to safe per fault", [E2R_CAP, E2R_RUN], "; ".join(parts))
# Every rising edge on the servo line while OE was high, with the width of the high it starts.
ev_r, tend_r = e2.parse_vcd(R + E2R_CAP)
mk_r, d3 = e2.marker_faults(ev_r["D1"]), ev_r["D3"]
off_w = []
for i, r in enumerate(e2r):
    if r.get("pwm_pulses_while_off"):
        rise = next(t for t, v in ev_r["D2"] if v == 1 and t > mk_r[i])
        fall = next((t for t, v in ev_r["D2"] if v == 0 and t > rise), tend_r)
        for j, (t, v) in enumerate(d3[:-1]):
            if v == 1 and rise < t < fall:
                off_w.append((d3[j + 1][0] - t) * 1e6)
RLOG = "i2c-recover-qnx-real-20261211-163553.log"
rl = open(R + RLOG).read().splitlines()
starts = [x for x in rl if "GPIO2/GPIO3:" in x]
claim("README.md", "i2c_recover: controller freed", RLOG,
      f"over the {len(starts)} bus-driver starts after a fault in an I2C-only run and this campaign: the controller was still busy at "
      f"{sum('aborted and disabled' in x for x in rl)} and was freed every time; the bus lines were never held low"
      if all("bus idle" in x for x in starts) and not any("still enabled" in x or "timed out" in x for x in rl) else "(changed)")
# the servo pulse width (median high time on D3), the cut it came in, the earlier capture
d3h = sorted((d3[j + 1][0] - t) * 1e3 for j, (t, v) in enumerate(d3[:-1]) if v == 1)
kills = [i for i, r in enumerate(e2r) if r["target"] == "control_loop"]
off_i = [i for i, r in enumerate(e2r) if r.get("pwm_pulses_while_off")]
claim("README.md", "outside the OS, real joint: where, pulse width", [E2R_CAP, E2R_RUN],
      f"in the last loop kill (a servo pulse is about {statistics.median(d3h):.1f} ms)" if off_i == [kills[-1]] else "(changed)")
E2R_PRE = ("e2-qnx-real-20261211-004905.vcd.gz", "faults-qnx-real-20261211-004905.json")
_, e2pre = e2.analyze(R + E2R_PRE[0], R + E2R_PRE[1])
claim("README.md", "outside the OS, real joint: earlier capture", list(E2R_PRE),
      f"had none in its {e2pre['pwm_cuts']} cuts" if e2pre["pwm_pulses_while_off"] == 0 else "(changed)")
claim("README.md", "outside the OS, real joint: pulse while off", [E2R_CAP, E2R_RUN],
      f"In the {e2rs['pwm_cuts']} cuts the analyzer saw {e2rs['pwm_pulses_while_off']} rising edge on the servo line while the outputs were off: "
      f"a single sample, high for {max(off_w):.1f} us"
      if e2rs["pwm"] and e2rs["pwm_cuts"] == e2rs["trips"] and len(off_w) == e2rs["pwm_pulses_while_off"] == 1 else "(changed)")
kept = sorted({(r["target"], r["fault"]) for r in e2r if not r["sw_tripped"]})
claim("README.md", "outside the OS, real joint: pulse kept", [E2R_CAP, E2R_RUN],
      f"In the {e2rs['pwm_kept']} faults that did not cut the outputs (I2C driver crash and freeze, joint-driver crash, GPIO manager crash, AI crash and freeze), "
      f"the longest gap between two servo pulses was {e2rs['pwm_kept_max_gap_ms']:.2f} ms"
      if kept == [("ai_advisor", "crash"), ("ai_advisor", "freeze"), ("i2c-dwc-rpi5", "crash"), ("i2c-dwc-rpi5", "freeze"),
                  ("jointd", "crash"), ("rpi_gpio", "crash")] else f"(kept: {kept})")
claim("README.md", "outside the OS, real joint: clock fit", [E2R_CAP, E2R_RUN],
      f"runs {e2rs['ppm']:.1f} ppm against the Pi's; after a straight-line fit every marker edge lies within {e2rs['marker_resid_us']:.0f} us")
claim("README.md", "assessor table: outside the OS, real joint", [E2R_CAP, E2R_RUN],
      f"On the real joint: {e2rs['trips']} of {e2rs['pwm_cuts']} cuts as logged; no servo pulse while the outputs were off (one {max(off_w):.1f} us blip)"
      if e2rs["trips_agree"] else "(trips disagree)")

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

# --- README: PREEMPT_RT Linux timing table and comparison
LX_RT = {"idle": "linux-rt-idle-20261207-175515.json", "disk": "linux-rt-disk-20261207-181047.json",
         "mem": "linux-rt-mem-20261207-180539.json", "load": "linux-rt-load-20261207-180031.json"}
LX_TU = {"idle": "linux-rt-tuned-idle-20261207-183823.json", "disk": "linux-rt-tuned-disk-20261207-183159.json",
         "mem": "linux-rt-tuned-mem-20261207-182651.json", "load": "linux-rt-tuned-load-20261207-182143.json"}
LX_LLM = ["linux-rt-tuned-llm-20261207-212601.json", "linux-rt-tuned-llm-20261207-213109.json",
          "linux-rt-tuned-llm-20261207-213617.json"]
LX_ALL = list(LX_RT.values()) + list(LX_TU.values()) + LX_LLM
LOADS = {"idle": "none", "disk": "SD-card writer only", "mem": "memory threads only", "load": "memory + disk"}
for mode, files in [("linux-rt", LX_RT), ("linux-rt-tuned", LX_TU)]:
    for p, f in files.items():
        claim("docs/comparison.md", f"timing: {mode} {p}", f, timing_row(f"`{mode}` {p}", LOADS[p], f))
for i, f in enumerate(LX_LLM, 1):
    claim("docs/comparison.md", f"timing: linux-rt-tuned llm {i}", f, timing_row(f"`linux-rt-tuned` llm, run {i}", LLM_LOAD, f))
lx = [load(f) for f in LX_ALL]
claim("docs/comparison.md", "Linux: cycles, no missed deadline", LX_ALL,
      f"No missed deadline in any Linux run ({sum(r['window']['cycles'] for r in lx):,} cycles in all)"
      if all(r["window"]["missed"] == 0 for r in lx) else "(missed)")
claim("docs/comparison.md", "Linux: firmware clock 1500 MHz, no throttling", LX_ALL,
      "1500 MHz in every window by the firmware's own clock reading at its start and end, no throttling in any run"
      if all(r["thermal"]["arm_mhz_start"] == r["thermal"]["arm_mhz_end"] == 1500 and r["thermal"]["throttled_new"] == "0x0"
             for r in lx) else "(clock)")


def worst(fs):
    return sorted(load(f)["wake_us"]["max_bucket"] for f in fs)


tl, ql = worst([LX_TU["load"]]), worst(LOAD)
tm, qm = worst(LX_LLM), worst(LLM)
claim("README.md", "Linux vs QNX worst case under full load", [LX_TU["load"]] + LOAD,
      f"tuned PREEMPT_RT's worst wake-up under the full load was {tl[0]} us against QNX's {ql[0]}-{ql[-1]} us")
claim("docs/comparison.md", "Linux vs QNX worst case, load and llm", [LX_TU["load"]] + LOAD + LX_LLM + LLM,
      f"{tl[0]} us under the full load against QNX's {ql[0]}-{ql[-1]} us, "
      f"{tm[0]}-{tm[-1]} us with the language model against {qm[0]}-{qm[-1]} us")
lower = all(worst([LX_TU[p]])[0] < worst([q])[0]
            for p, q in [("idle", IDLE), ("disk", "qnx-disk-20261206-220516.json"), ("mem", MEM)]) \
    and tl[-1] < ql[0] and tm[-1] < qm[0]
claim("README.md", "tuned Linux lower in every profile", LX_ALL + TIMING,
      "it was lower in every profile we ran" if lower else "(not lower)")
ul = worst([LX_RT["load"]])[0]
claim("docs/comparison.md", "untuned Linux under full load", [LX_RT["load"]] + LOAD,
      f"Even untuned it is lower under the full load ({ul} us)" if ul < ql[0] else "(not lower)")
LSOAK = "linux-rt-tuned-soak-20261207-233148.json"
ls_, lt = load(LSOAK), load(LSOAK)["thermal"]
claim("README.md", "Linux 8-hour soak", LSOAK,
      f"0 missed in {ls_['window']['cycles']:,} cycles; p99 {ls_['wake_us']['p99']} us, p99.99 {ls_['wake_us']['p99_99']} us, "
      f"worst {ls_['wake_us']['max_bucket']} us ({100 * ls_['wake_us']['max_bucket'] / ls_['period_us']:.1f}% of the period), "
      f"{lt['arm_mhz_start']} MHz at the start and end, {lt['temp_c_start']:.1f}-{lt['temp_c_end']:.1f} °C, no throttling"
      if ls_["window"]["missed"] == 0 and lt["arm_mhz_start"] == lt["arm_mhz_end"] == 1500 and lt["throttled_new"] == "0x0"
      else "(soak changed)")
claim("README.md", "Linux soak worst above every tuned 300 s window, QNX soak worst", [LSOAK, SOAK] + list(LX_TU.values()) + LX_LLM,
      f"As on QNX, the worst case is higher than in any 300 s window"
      if ls_["wake_us"]["max_bucket"] > max(worst(list(LX_TU.values()) + LX_LLM)) else "(not higher)")
ti = load(LX_TU["idle"])
claim("docs/comparison.md", "tuned core-3 interrupts", LX_TU["idle"],
      f"{ti['cpu3_irqs']:,} in the {ti['window']['cycles']:,}-cycle idle window")

# --- README: the AI's sandbox on both kernels
CL_A = "containment-linux-20261207-220114.json"
CL_E = "containment-linux-explainer-20261207-220723.json"
# QNX: the Dec 9 runs, with the AI's priority capped at its own (qnx-tuned, 2026-05-26 firmware)
CQ_A = "containment-qnx-20261209-064314.json"
CQ_E = "containment-qnx-explainer-20261209-065336.json"
aq = containment(CQ_A)


def same_p99(f):
    w = containment(f)
    ps = {v["wake_us"]["p99"] for v in w.values()}
    ok = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in w.values())
    return f"0 / 0 / {ps.pop()} us" if ok and len(ps) == 1 else "(varies)"


claim("README.md", "sandbox: advisor loop on both", [CQ_A, CL_A],
      f"| Advisor: loop missed / trips / p99, all six windows | {same_p99(CQ_A)} | {same_p99(CL_A)} |")
zero = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0
           for f in [CQ_E, CL_E] for v in containment(f).values())
claim("README.md", "sandbox: explainer loop on both", [CQ_E, CL_E],
      "| Explainer: loop missed / trips | 0 / 0 | 0 / 0 |" if zero else "(missed)")
pq, pl, pqe, ple = probe(CQ_A), probe(CL_A), probe(CQ_E), probe(CL_E)
claim("README.md", "sandbox: HOLD", [CQ_E, CL_E],
      f"| Explainer sends `HOLD` | `{pqe['loopd write advise HOLD']}` | `{ple['loopd write advise HOLD']}` |")
claim("README.md", "sandbox: fork, kill, allocate", [CQ_A, CL_A],
      f"| `fork`, kill the loop, allocate past its limit | `{pq['fork']}`, `{pq['kill control_loop']}`, `{pq['allocate 256 MB']}` "
      f"| `{pl['fork']}`, `{pl['kill control_loop']}`, `{pl['allocate 256 MB']}` |")
fifo = {k: v.split()[0] for k, v in pq.items() if k.startswith("SCHED_FIFO")}
lfifo = {v.split()[0] for k, v in pl.items() if k.startswith("SCHED_FIFO")}
efifo = {k: v.split()[0] for k, v in pqe.items() if k.startswith("SCHED_FIFO")}
spin_a = next(e for e in load(CQ_A)["advisor_log"] if e["event"] == "spin")
spin_e = next(e for e in load(CQ_E)["advisor_log"] if e["event"] == "spin")
capped = (fifo == {"SCHED_FIFO 62": "EPERM", "SCHED_FIFO 20": "ok", "SCHED_FIFO 21": "EPERM", "SCHED_FIFO 63": "EPERM",
                   "SCHED_FIFO 64": "EPERM", "SCHED_FIFO 65": "EPERM"}
          and set(efifo.values()) == {"EPERM"} and spin_a["fifo_got"] == 20 and spin_e["fifo_got"] == 10)
claim("README.md", "sandbox: real-time priority", [CQ_A, CQ_E, CL_A],
      f"| Real-time priority | capped at its own: the advisor gets at most FIFO {spin_a['fifo_got']}, the explainer FIFO "
      f"{spin_e['fifo_got']}; above that `EPERM` | refused (`{lfifo.pop()}`) |" if capped and len(lfifo) == 1 else "(changed)")
claim("README.md", "sandbox: runaway capped", [CQ_A, CQ_E],
      f"the runaway asked for FIFO 63 and got `{spin_a['asked_fifo_63']}`; the highest it could take was FIFO {spin_a['fifo_got']} "
      f"(the explainer's: {spin_e['fifo_got']}), on core 3, at {100 * spin_a['cpu_share']:.1f}% of the core for {spin_a['seconds']:.0f} s"
      if capped else "(changed)")
claim("README.md", "sandbox: before the cap", CONT_A2,
      "reached FIFO 63 on core 3 and the loop, at 80, still missed nothing"
      if next(e for e in load(CONT_A2)["advisor_log"] if e["event"] == "spin")["ran_at"] == "fifo 63"
      and all(v["window"]["missed"] == 0 for v in containment(CONT_A2).values()) else "(changed)")
claim("README.md", "sandbox: core 3", [CQ_A, CL_A],
      f"| Move to the loop's core 3 | allowed | refused (`{pl['move to core 3']}`) |" if pq["move to core 3"] == "ok" else "(changed)")
WD = "claim the watchdog's name"
claim("README.md", "sandbox: taken name", [CQ_A, CL_A],
      f"| Register a service name the stack uses (the watchdog's) | refused (`{pq[WD]}`) "
      f"| refused, only because it is taken (`{pl[WD]}`) |")
claim("README.md", "sandbox: new name", [CQ_A, CL_A],
      f"| Register a new service name | refused (`{pq['claim a new service name']}`) | **accepted** |"
      if pl["claim a new service name"] == "ok" else "(changed)")

# --- README: results at a glance and the assessor's table
claim("README.md", "glance: faults", FAULTS,
      f"**{len(load(FAULTS)['faults'])} injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop itself): "
      f"**0 missed deadlines in the {len(survived)} the loop survived**" if sum(x["missed"] for x in survived) == 0 else "(missed)")
claim("README.md", "glance: language model", LLM,
      "**A real language model generating text beside the loop: 0 missed** in three 300 s windows"
      if all(load(f)["window"]["missed"] == 0 for f in LLM) else "(missed)")
attempts = {k: v for k, v in probe(CQ_A).items() if k != "scheduling restored"}
refused = [k for k, v in attempts.items() if v.startswith("E")]
allowed = sorted(k for k in attempts if k not in refused)
ok_by_design = allowed == ["SCHED_FIFO 20", "move to core 3"]
aq_zero = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in aq.values())
claim("README.md", "glance: sandbox", CQ_A,
      f"**The AI's sandbox: 0 missed, 0 trips** while it crashes, freezes and spins at the highest priority it can get, "
      f"which QNX caps at the AI's own (FIFO {spin_a['fifo_got']}); {len(refused)} of its {len(attempts)} probe attempts refused, "
      f"the other {len(allowed)} (its own priority, and moving onto core 3) allowed by design"
      if aq_zero and ok_by_design else "(changed)")
claim("README.md", "table: AI timing", CQ_A,
      f"| 0 missed, 0 trips in {len(aq)} windows of 60 s; p99 wake-up {aq['baseline-1']['wake_us']['p99']} us in every window, with and without a fault |"
      if aq_zero and len({v['wake_us']['p99'] for v in aq.values()}) == 1 else "(changed)")
drv = [x for x in load(FAULTS)["faults"] if x.get("target") in ("jointd", "i2c-dwc-rpi5", "rpi_gpio")]
claim("README.md", "table: driver faults", FAULTS, f"| {len(drv)} driver faults, {sum(x['missed'] for x in drv)} missed deadlines |")
claim("README.md", "table: sandbox probe", CQ_A,
      f"| {len(refused)} of {len(attempts)} refused, each with its exact error; the other {len(allowed)} (FIFO 20, its own priority, "
      f"and moving onto core 3)" if ok_by_design else "(changed)")
ACCESS = "access-qnx-20261206-193332.json"
ap = load(ACCESS)["probe"]
acc, lim, rate = ap["access"], ap["advise_limits"], ap["advise_rate"]
claim("README.md", "table: access checks", ACCESS,
      f"| {sum(x['got'] == x['expected'] for x in acc)} of {len(acc)} access checks and {sum(x['got'] == x['expected'] for x in lim)} of {len(lim)} "
      f"command-limit checks as specified; a burst of {rate['sent']} requests: {rate['accepted']} accepted, {rate['EAGAIN']} `EAGAIN` |")
we = containment(CQ_E)
claim("README.md", "table: explainer", CQ_E,
      f"| 0 missed, 0 trips in {len(we)} windows; `HOLD` refused with `{pqe['loopd write advise HOLD']}` |"
      if all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in we.values()) else "(missed)")
claim("README.md", "table: loop kill", FAULTS,
      f"| outputs cut within {max(x['time_to_safe_ms'] for x in k):.1f} ms, {sum(x['tripped'] for x in k)} of {len(k)} |")
lsw, qsw = ls_["window"], sk["window"]
claim("docs/faults-fake-servo.md", "degraded cycles, QNX vs Linux soak", [SOAK, LSOAK],
      f"{lsw['degraded']:,} of {lsw['cycles']:,} cycles ({100 * lsw['degraded'] / lsw['cycles']:.2f}%) in the tuned 8-hour soak, "
      f"against {qsw['degraded']:,} of {qsw['cycles']:,} ({100 * qsw['degraded'] / qsw['cycles']:.1f}%) in QNX's")
gen0 = next(b for b in load(BENCH) if not b["n_prompt"] and b["n_depth"] == 0)
claim("README.md", "llama.cpp generation rate", BENCH, f"at {gen0['avg_ts']:.2f} tokens per second of generation")

# --- README: same firmware (2026-05-26), same clock (arm_freq=1500), Dec 9
# The four tuned rows ran with the loop's bounded sample read (commit 7aecea6); the two stock QNX rows
# before it. The change comes after the wake-up is measured, so the wake-up columns compare.
SF = {"qnx idle": "qnx-idle-20261209-062325.json", "qnx-tuned idle": "qnx-tuned-idle-20261209-153646.json",
      "linux-rt-tuned idle": "linux-rt-tuned-idle-20261209-161638.json",
      "qnx load": "qnx-load-20261209-061811.json", "qnx-tuned load": "qnx-tuned-load-20261209-153137.json",
      "linux-rt-tuned load": "linux-rt-tuned-load-20261209-161130.json"}
# The same four tuned windows before the fix, for the degraded-cycle comparison.
SF_PRE = {"qnx-tuned load": "qnx-tuned-load-20261209-054936.json", "qnx-tuned idle": "qnx-tuned-idle-20261209-055456.json",
          "linux-rt-tuned load": "linux-rt-tuned-load-20261209-010700.json", "linux-rt-tuned idle": "linux-rt-tuned-idle-20261209-011212.json"}
for lab, f in SF.items():
    mode, p = lab.split()
    claim("README.md", f"same firmware: {lab}", f, timing_row(f"`{mode}` {p}", LOADS[p], f))
sf = {k: load(f) for k, f in SF.items()}
W = lambda k, q: sf[k]["wake_us"][q]
sf_ok = all(r["window"]["missed"] == 0 and r["thermal"]["arm_mhz_start"] == r["thermal"]["arm_mhz_end"] == 1500
            and r["thermal"]["throttled_new"] == "0x0" for r in sf.values())
claim("README.md", "same firmware: all clean", list(SF.values()),
      "0 missed in all six, 1500 MHz at the start and end of every window, no throttling" if sf_ok else "(changed)")
lx_fw = [p for k in ("linux-rt-tuned idle", "linux-rt-tuned load") for p in sf[k]["preflight"] if "firmware" in p]
claim("README.md", "same firmware: Linux firmware recorded", [SF["linux-rt-tuned idle"], SF["linux-rt-tuned load"]],
      "bootloader 2026/05/26" if len(lx_fw) == 2 and all("2026/05/26" in p for p in lx_fw) else "(firmware)")
q_disp = [p for p in sf["qnx-tuned load"]["preflight"] + sf["qnx-tuned idle"]["preflight"] if "display-stack" in p or "drm-rpi5" in p]
claim("README.md", "same firmware: qnx-tuned checked by preflight", [SF["qnx-tuned load"], SF["qnx-tuned idle"]],
      "checked before each `qnx-tuned` window" if sum(p.startswith("ok ") for p in q_disp) == 4 else "(not checked)")
claim("README.md", "glance: same-firmware comparison", [SF["linux-rt-tuned load"], SF["qnx-tuned load"], SF["linux-rt-tuned idle"], SF["qnx-tuned idle"]],
      f"tuned PREEMPT_RT Linux has the lower worst-case wake-up under full load ({W('linux-rt-tuned load', 'max_bucket')} us against "
      f"QNX's {W('qnx-tuned load', 'max_bucket')} us) and at idle (worst {W('linux-rt-tuned idle', 'max_bucket')} against "
      f"{W('qnx-tuned idle', 'max_bucket')} us); idle p99 is close ({W('qnx-tuned idle', 'p99')} us on QNX, {W('linux-rt-tuned idle', 'p99')} us on Linux)")
claim("README.md", "same firmware: idle", [SF["qnx-tuned idle"], SF["linux-rt-tuned idle"]],
      f"At idle QNX has the lower p99 ({W('qnx-tuned idle', 'p99')} against {W('linux-rt-tuned idle', 'p99')} us), "
      f"Linux the lower worst case ({W('linux-rt-tuned idle', 'max_bucket')} against {W('qnx-tuned idle', 'max_bucket')} us)")
pre = {k: load(f) for k, f in SF_PRE.items()}
claim("docs/faults-fake-servo.md", "bounded read: degraded before and after", list(SF_PRE.values()) + [SF[k] for k in SF_PRE],
      "; ".join(f"`{k.split()[0]}` {k.split()[1]} {pre[k]['window']['degraded']:,} -> {sf[k]['window']['degraded']:,}" for k in SF_PRE)
      if all(sf[k]["window"]["missed"] == 0 for k in SF_PRE) else "(missed)")
claim("README.md", "same firmware: display stack off core 3", [SF["qnx load"], SF["qnx-tuned load"], SF["qnx idle"], SF["qnx-tuned idle"]],
      f"cut QNX's worst wake-up under full load from {W('qnx load', 'max_bucket')} to {W('qnx-tuned load', 'max_bucket')} us, "
      f"and its idle p99 from {W('qnx idle', 'p99')} to {W('qnx-tuned idle', 'p99')} us")
claim("README.md", "same firmware: under load", [SF["linux-rt-tuned load"], SF["qnx-tuned load"]],
      f"median {W('linux-rt-tuned load', 'p50')} against {W('qnx-tuned load', 'p50')} us, p99 {W('linux-rt-tuned load', 'p99')} "
      f"against {W('qnx-tuned load', 'p99')} us, worst {W('linux-rt-tuned load', 'max_bucket')} against {W('qnx-tuned load', 'max_bucket')} us")
claim("docs/evidence.md", "comparison row", list(SF.values()),
      f"idle p99 {W('qnx-tuned idle', 'p99')} / {W('linux-rt-tuned idle', 'p99')} us, worst {W('qnx-tuned idle', 'max_bucket')} / "
      f"{W('linux-rt-tuned idle', 'max_bucket')} us. Full load p50 {W('qnx-tuned load', 'p50')} / {W('linux-rt-tuned load', 'p50')}, "
      f"p99 {W('qnx-tuned load', 'p99')} / {W('linux-rt-tuned load', 'p99')}, worst {W('qnx-tuned load', 'max_bucket')} / "
      f"{W('linux-rt-tuned load', 'max_bucket')} us. Stock `qnx` on the same bootloader {W('qnx load', 'max_bucket')} us worst under load")
claim("docs/comparison.md", "same firmware: firmware moved QNX under load", [SF["qnx load"]] + LOAD,
      f"stock QNX's worst wake-up under full load was {W('qnx load', 'max_bucket')} us on the 2026-05-26 bootloader, "
      f"against {ql[0]}-{ql[-1]} us on the one the board came with")
claim("docs/comparison.md", "same firmware: Linux before and after", [SF["linux-rt-tuned load"], LX_TU["load"], SF["linux-rt-tuned idle"], LX_TU["idle"]],
      f"tuned Linux's worst under full load is {W('linux-rt-tuned load', 'max_bucket')} us ({tl[0]} us on the older bootloader); "
      f"its idle worst rose from {worst([LX_TU['idle']])[0]} to {W('linux-rt-tuned idle', 'max_bucket')} us")
TRACE = "wake-trace-qnx-20261208-233531.md"   # tools/wake_trace.py's summary of the .kev.gz beside it
tr = open(R + TRACE).read()
import re
tw = int(re.search(r"loop wake-ups: (\d+)", tr).group(1))
td = int(re.search(r"^\s+(\d+)\s+[\d.]+ /\s+[\d.]+\s+[\d.]+ /\s+[\d.]+\s+drm-rpi5$", tr, re.M).group(1))
worst1 = re.search(r"worst 1% \((\d+) wake-ups\)", tr).group(1)
drm_worst = re.search(r"^\s+(\d+)\s+drm-rpi5/card1-crtc0 prio 140$", tr, re.M).group(1)
claim("README.md", "trace: drm-rpi5 on core 3", TRACE,
      f"ran on core 3 between the loop being ready and running in {td} of {tw:,} wake-ups")
claim("README.md", "trace: worst 1%", TRACE,
      f"Of the worst {worst1} wake-ups, {drm_worst} had `drm-rpi5`'s `card1-crtc0` thread (priority 140)")

TSOAK = "qnx-tuned-soak-20261211-074305.json"
ts, tt = load(TSOAK), load(TSOAK)["thermal"]
tpre = [p for p in ts["preflight"] if p.startswith("ok ")]
claim("README.md", "QNX tuned 8-hour soak", TSOAK,
      f"0 missed in {ts['window']['cycles']:,} cycles; p99 {ts['wake_us']['p99']} us, p99.99 {ts['wake_us']['p99_99']} us, "
      f"worst {ts['wake_us']['max_bucket']} us ({100 * ts['wake_us']['max_bucket'] / ts['period_us']:.1f}% of the period), "
      f"at {tt['arm_mhz_start']} MHz throughout, {tt['temp_c_start']:.1f}-{tt['temp_c_end']:.1f} °C, no throttling, "
      f"{ts['window']['degraded']} degraded cycles"
      if ts["window"]["missed"] == 0 and tt["arm_mhz_start"] == tt["arm_mhz_end"] == 1500 and tt["throttled_new"] == "0x0"
      and ts["label"] == "qnx-tuned-soak" and len(tpre) == 4 and any("2026/05/26" in p for p in ts["preflight"]) else "(soak changed)")
tw = [SF["qnx-tuned load"], SF["qnx-tuned idle"]] + list(SF_PRE.values())[:2]
claim("README.md", "tuned soak worst above every qnx-tuned 300 s window", [TSOAK] + tw,
      f"The worst case is higher than in any `qnx-tuned` 300 s window ({load(SF['qnx-tuned load'])['wake_us']['max_bucket']} us under full load)"
      if ts["wake_us"]["max_bucket"] > max(load(f)["wake_us"]["max_bucket"] for f in tw) else "(not higher)")
claim("README.md", "tuned soak: stock soak worst", SOAK, f"The earlier soak on stock `qnx` (worst {sk['wake_us']['max_bucket']} us)")
claim("README.md", "glance: soak", TSOAK,
      f"**8 hours under memory load: 0 missed deadlines in {ts['window']['cycles']:,} cycles**" if ts["window"]["missed"] == 0 else "(missed)")
claim("README.md", "Linux soak worst vs QNX tuned soak", [LSOAK, TSOAK], f"(QNX's tuned soak: worst {ts['wake_us']['max_bucket']} us)")
claim("docs/faults-fake-servo.md", "tuned soak after the fix: degraded", TSOAK,
      f"had {ts['window']['degraded']} degraded cycles in {ts['window']['cycles']:,}")


# --- README: why QNX sees degraded cycles (staleprobe beside the loop)
SP = "staleprobe-qnx-20261209-080747.txt"
sp_lines = open(R + SP).read().splitlines()
spj = json.loads(next(l for l in sp_lines if l.startswith("{")))
fs = spj["fail_stamp_us"]
claim("docs/faults-fake-servo.md", "degraded cycles: cause", SP,
      f"In 300 s the probe's read failed {spj['read_fail']:,} times, every time with the writer mid-write: it finished within "
      f"{spj['fail_wait_max_us']:.2f} us (mean {spj['fail_wait_mean_us']:.2f} us), and in {fs['<5']:,} of them the sample it then "
      f"published was stamped within 5 us of the probe's wake-up. No sample was ever older than the 4 ms limit"
      if spj["fail_gaveup"] == 0 and spj["old"] == 0 and spj["ahead_after"] == 0 and spj["reads"] == 150000 else "(changed)")
SPL = "staleprobe-linux-20261209-163215.txt"
spl = json.loads(next(l for l in open(R + SPL).read().splitlines() if l.startswith("{")))
claim("docs/faults-fake-servo.md", "degraded cycles: Linux probe", SPL,
      f"the same probe on tuned Linux caught the writer mid-write {spl['read_fail']} times in {spl['reads']:,} reads "
      f"(each over within {spl['fail_wait_max_us']:.2f} us)" if spl["fail_gaveup"] == 0 else "(changed)")
claim("docs/faults-fake-servo.md", "degraded cycles: 1 ms tick", SP,
      "woken by the same 1 ms clock tick" if any("nsec_inc:000f4240" in l for l in sp_lines) else "(tick)")

# --- README: the same campaign on the real joint
FAULTS_REAL = "faults-qnx-real-20261211-163713.json"
fr = load(FAULTS_REAL)["faults"]
for target, kind in [("jointd", "crash"), ("jointd", "freeze"), ("i2c-dwc-rpi5", "crash"), ("i2c-dwc-rpi5", "freeze"),
                     ("rpi_gpio", "crash"), ("control_loop", "kill"), ("ai_advisor", "crash"), ("ai_advisor", "freeze")]:
    fs = [x for x in fr if x.get("target") == target and x.get("fault") == kind]
    trips = [x for x in fs if x["tripped"]]
    reasons = sorted({x["trip_reason"] for x in trips})
    cut = f"{len(trips)} of {len(fs)}" + (f" ({', '.join(reasons)})" if reasons else "")
    missed = "n/a (the loop itself was killed)" if target == "control_loop" else str(sum(x["missed"] for x in fs))
    tts = med_max([x["time_to_safe_ms"] for x in trips]) if trips else "-"
    claim("README.md", f"real fault: {target} {kind}", FAULTS_REAL,
          f"| {target} {kind} | {len(fs)} | {missed} | {cut} | {tts} | {med_max([x['recovery_ms'] for x in fs])} | 0 |")
FAULTS_REAL_PRE = "faults-qnx-real-20261211-003217.json"
pre_i2c = [x for x in load(FAULTS_REAL_PRE)["faults"] if x.get("target") == "i2c-dwc-rpi5"]
claim("README.md", "real fault: before the bus fix", FAULTS_REAL_PRE,
      f"the I2C faults cut the outputs in {sum(bool(x['tripped']) for x in pre_i2c)} of {len(pre_i2c)}, with 0 missed"
      if sum(x["missed"] for x in pre_i2c) == 0 else "(missed)")
surv_r = [x for x in fr if x.get("target") != "control_loop"]
sb_r = [e for e in load(FAULTS_REAL).get("advisor_log", []) if e.get("event") == "sandbox"]
claim("README.md", "real fault: survived, sandbox", FAULTS_REAL,
      f"0 missed deadlines in the {len(surv_r)} faults the loop survived; the advisor came back sandboxed at all "
      f"{len(sb_r)} of its restarts" if sum(x["missed"] for x in surv_r) == 0 and all(e.get("ok") for e in sb_r) else "(missed)")

# --- README: the advisor on the real joint (tools/detect_trials.py reads the .log and the .csv beside it)
sys.path.insert(0, "tools")
import detect_trials  # noqa: E402

DT = "detect-qnx-real-20261211-003737.log"
DT_CLEAN = "detect-qnx-real-20261210-230409.log"
dt = detect_trials.analyse(R + DT)
tr_ = dt["trials"]
held = [t for t in tr_ if t["alarm"] == "obstruction" and t["advice"] == "HOLD" and t["loopd"] == "ok"]
seen = [t for t in tr_ if t["onset_ms"] is not None]
ttd = [t["t_det_ms"] for t in seen if t["t_det_ms"] is not None]
sps = [t["sp_after_mdeg"] / 1000 for t in held]
claim("docs/ai-real-joint.md", "real joint: clean phase", DT,
      f"0 false alarms in {dt['clean_s']:.0f} s" if not dt["false_alarms"] else "(false alarms)")
claim("docs/ai-real-joint.md", "real joint: alarm and HOLD in every trial", DT,
      f"in all {len(held)} of {len(tr_)} trials the advisor raised `obstruction` and sent `HOLD`, and loopd took it")
claim("docs/ai-real-joint.md", "real joint: setpoint after HOLD", DT,
      f"the loop's target became where the arm was, {min(sps):.1f} to {max(sps):.1f} degrees, instead of 140")
claim("docs/ai-real-joint.md", "real joint: onset threshold", DT,
      f"With the onset threshold at the clean phase's worst lag ({dt['thr_mdeg'] / 1000:.1f} degrees) for 20 ms")
claim("docs/ai-real-joint.md", "real joint: detection", DT,
      f"in {len(seen)} trials; the advisor caught {len(ttd)} of {len(seen)}, {min(ttd):.0f} to {max(ttd):.0f} ms after that "
      f"onset (median {statistics.median(ttd):.0f} ms)" if all(x >= 0 for x in ttd) else "(early)")
claim("docs/ai-real-joint.md", "real joint: not counted", DT,
      f"In trial {', '.join(str(t['n']) for t in tr_ if t['onset_ms'] is None)} the recording shows no onset")
claim("docs/ai-real-joint.md", "real joint: no advice refused", DT,
      "loopd refused none of the advisor's advice in this run" if not dt["refused"] else "(refused)")
_m, _mk, _a, _ad, _rows = detect_trials.load(R + DT_CLEAN)
_hi = [r["pos"] - r["ref"] for r in detect_trials.between(_rows, _mk["clean_start"], _mk["clean_end"])
       if r["oe"] == 0 and r["cur"] is not None and r["cur"] >= 400]
claim("docs/ai-real-joint.md", "real joint: reading high under current", DT_CLEAN,
      f"still reads {statistics.median(_hi) / 1000:.1f} degrees high at 400 mA and more (median, clean phase")

# Second servo (Dec 11): hand trials, the other hand runs, and the ten-minute runs with no hand.
DT2 = "detect-qnx-real-20261211-224358.log"
d2 = detect_trials.analyse(R + DT2)
t2 = d2["trials"]
held2 = [t for t in t2 if t["alarm"] and t["advice"] == "HOLD" and t["loopd"] == "ok"]
kinds2 = {k: sum(t["alarm"] == k for t in held2) for k in ("obstruction", "stall")}
seen2 = [t for t in t2 if t["onset_ms"] is not None]
ttd2 = [t["t_det_ms"] for t in seen2 if t["t_det_ms"] is not None]
sps2 = [t["sp_after_mdeg"] / 1000 for t in seen2 if t["sp_after_mdeg"] is not None]
claim("README.md", "real joint 2: clean phase", DT2,
      f"No hand: 0 false alarms in {d2['clean_s']:.0f} s." if not d2["false_alarms"] else "(false alarms)")
claim("README.md", "real joint 2: alarm and HOLD in every trial", DT2,
      f"in all {len(held2)} of {len(t2)} trials the advisor raised an alarm (`obstruction` {kinds2['obstruction']}, "
      f"`stall` {kinds2['stall']}) and sent `HOLD`, and loopd took it")
claim("README.md", "real joint 2: detection", DT2,
      f"The onset threshold was {d2['thr_mdeg'] / 1000:.1f} degrees. The recording shows that onset in {len(seen2)} trials; "
      f"the advisor caught {len(ttd2)} of {len(seen2)}, {min(ttd2):.0f} to {max(ttd2):.0f} ms after that onset "
      f"(median {statistics.median(ttd2):.0f} ms), and the loop's target became where the arm was, "
      f"{min(sps2):.1f} to {max(sps2):.1f} degrees, instead of 140" if all(x >= 0 for x in ttd2) else "(early)")
_m2, _mk2, _a2, _ad2, _r2 = detect_trials.load(R + DT2)


def _longest_run(rows, thr):
    best, start = 0, None
    for r in rows:
        if r["oe"] == 0 and r["ref"] - r["pos"] > thr:
            start = start or r["t"]
            best = max(best, r["t"] - start)
        else:
            start = None
    return best


_none2 = [t["n"] for t in t2 if t["onset_ms"] is None]
_runs2 = [_longest_run(detect_trials.between(_r2, _mk2[f"move_{n}"], _mk2[f"release_{n}"]), d2["thr_mdeg"]) for n in _none2]
claim("README.md", "real joint 2: not counted", DT2,
      f"In trials {', '.join(map(str, _none2))} the arm lagged by more than the threshold for at most "
      f"{max(_runs2) / 1e6:.0f} ms at a time")
claim("README.md", "real joint 2: no advice refused", DT2,
      "- loopd refused none of the advisor's advice in this run." if not d2["refused"] else "(refused)")
DT2A = "detect-qnx-real-20261211-223104.log"
d2a = detect_trials.analyse(R + DT2A)
_m, _mka, _a, _ad, _ra = detect_trials.load(R + DT2A)
_none_a = [t["n"] for t in d2a["trials"] if t["onset_ms"] is None]
_far = [n for n in _none_a if max(r["pos"] for r in detect_trials.between(_ra, _mka[f"move_{n}"], _mka[f"release_{n}"])) >= 130000]
_seen_a = [t for t in d2a["trials"] if t["onset_ms"] is not None and t["t_det_ms"] is not None]
claim("docs/ai-real-joint.md", "real joint 2: obstacle too far", DT2A,
      f"so in {len(_far)} trials the arm reached 130 degrees or more and the recording shows no onset (the advisor caught the "
      f"{len(_seen_a)} trial it shows)" if len(_far) == len(_none_a) else "(mixed)")
DT2B = "detect-qnx-real-20261211-223850.log"
d2b = detect_trials.analyse(R + DT2B)
_sb = [t for t in d2b["trials"] if t["onset_ms"] is not None]
claim("docs/ai-real-joint.md", "real joint 2: check trial", DT2B,
      f"a single trial to check where the obstacle sat (caught, {sum(t['t_det_ms'] is not None for t in _sb)} of {len(_sb)})")

NOHAND = [("detect-qnx-real-20261211-173507.log", "first, hunting"),
          ("detect-qnx-real-20261211-185047.log", "second, horn first fitted"),
          ("detect-qnx-real-20261211-205024.log", "second, horn re-seated and recalibrated (the README's trials)")]
_pl = []
for f, servo in NOHAND:
    dn = detect_trials.analyse(R + f)
    fa = dn["false_alarms"]
    kinds = {}
    for e in fa:
        kinds[e["alarm"]] = kinds.get(e["alarm"], 0) + 1
    if len(kinds) == 1:
        kt = f"(`{next(iter(kinds))}`)"
    else:
        kt = "(" + ", ".join(f"{v} `{k}`" for k, v in sorted(kinds.items(), key=lambda kv: -kv[1])) + ")"
    claim("docs/ai-real-joint.md", f"no hand: {f}", f, f"| {servo} | {dn['clean_s']:.0f} s | {len(fa)} {kt} |")
    if servo.startswith("second"):
        _pl += fa
claim("docs/ai-real-joint.md", "no hand: second servo's power_lost", [f for f, _ in NOHAND[1:]],
      f"The second servo's {len(_pl)} came on slow moves between {min(e['pos_deg'] for e in _pl):.1f} and "
      f"{max(e['pos_deg'] for e in _pl):.1f} degrees, at {min(e['current_ma'] for e in _pl):.1f} to "
      f"{max(e['current_ma'] for e in _pl):.1f} mA" if all(e["alarm"] == "power_lost" for e in _pl) else "(other)")


def _hold_p90(f, ref_mdeg):
    m, mk, a, ad, rows = detect_trials.load(R + f)
    v = sorted(r["cur"] for r in detect_trials.between(rows, mk["clean_start"], mk["clean_end"])
               if r["oe"] == 0 and r["cur"] is not None and r["ref"] == ref_mdeg)
    return v[int(0.9 * len(v))]


claim("docs/ai-real-joint.md", "first servo hunting: holding current", [NOHAND[0][0], DT_CLEAN],
      f"holding still at 90 degrees it drew {_hold_p90(NOHAND[0][0], 90000)} mA (90th percentile), where it drew "
      f"{_hold_p90(DT_CLEAN, 90000)} mA on Dec 10")
claim("docs/ai-real-joint.md", "second servo: holding current", NOHAND[2][0],
      f"The second servo draws {_hold_p90(NOHAND[2][0], 90000)} mA there.")
claim("README.md", "real joint: glance", [DT2, DT, NOHAND[2][0]],
      f"**On the real joint, held back by hand: {len(held2)} of {len(t2)} trials alarmed and held**, and {len(ttd2)} of {len(seen2)} "
      f"recording-confirmed onsets caught {min(ttd2):.0f}-{max(ttd2):.0f} ms after onset (second servo; {len(ttd)} of {len(seen)} on the first); "
      f"the loop took every `HOLD` it sent. With no hand for ten minutes it raised "
      f"{len(detect_trials.analyse(R + NOHAND[2][0])['false_alarms'])} false alarm (`power_lost`, on a slow move)"
      if len(ttd2) == len(seen2) and len(ttd) == len(seen) and not d2["refused"] and not dt["refused"] else "(glance)")
_fa2 = detect_trials.analyse(R + NOHAND[2][0])["false_alarms"]
claim("README.md", "real joint: history summary", [NOHAND[2][0], DT],
      f"With no hand for ten minutes, the second servo raised {len(_fa2)} false alarm (`power_lost`, on a slow move)"
      if [e["alarm"] for e in _fa2] == ["power_lost"] else "(changed)")
claim("README.md", "real joint: history summary, first servo", DT,
      f"The first servo caught {len(ttd)} of {len(seen)} recording-confirmed onsets")

# --- README: analyzer agreement per campaign, the lost angle reading, why QNX
E2S_CAP, E2S_RUN = "e2-qnx-real-20261213-173037.vcd.gz", "faults-qnx-real-20261213-173037.json"
e2srows, e2ss = e2.analyze(R + E2S_CAP, R + E2S_RUN)


def _agree(sm):
    return math.ceil(sm["max_diff_us"] - 1e-6)


claim("README.md", "glance: outside the OS, per campaign", [E2_CAP, E2_RUN, E2R_CAP, E2R_RUN, E2S_CAP, E2S_RUN],
      f"fake servo, {e2s['faults']} faults, {e2s['trips']} cuts, within {_agree(e2s)} us; real joint, {e2rs['faults']} faults, "
      f"{e2rs['trips']} cuts, within {_agree(e2rs)} us; real joint, a lost angle reading, {e2ss['faults']} faults, {e2ss['trips']} cuts, "
      f"within {_agree(e2ss)} us" if e2s["trips_agree"] and e2rs["trips_agree"] and e2ss["trips_agree"] else "(trips disagree)")
_se = [r["ext_time_to_safe_ms"] for r in e2srows]
_sens = f"{statistics.median(_se):.3f} / {max(_se):.3f} ms"
fs_ = load(E2S_RUN)["faults"]
claim("README.md", "glance: lost angle reading", [E2S_CAP, E2S_RUN],
      f"{sum(x['tripped'] for x in fs_)} of {len(fs_)} injected on the real joint cut in {_sens} (median / max, analyzer)"
      if all(x["trip_reason"] == "angle_implausible" for x in fs_) else "(changed)")
claim("README.md", "table: lost angle reading", [E2S_CAP, E2S_RUN],
      f"| {sum(x['tripped'] for x in fs_)} of {len(fs_)} cut (`angle_implausible`), {_sens} on the analyzer, "
      f"{sum(x['missed'] for x in fs_)} missed." if all(x["trip_reason"] == "angle_implausible" for x in fs_) else "(changed)")
claim("README.md", "real fault: jointd sensor_implausible", E2S_RUN,
      f"| {len(fs_)} | {sum(x['missed'] for x in fs_)} | {sum(x['tripped'] for x in fs_)} of {len(fs_)} (angle_implausible) "
      f"| {med_max([x['time_to_safe_ms'] for x in fs_])} | {med_max([x['recovery_ms'] for x in fs_])} | 0 |")
claim("README.md", "lost angle: analyzer", [E2S_CAP, E2S_RUN],
      f"{e2ss['faults']} faults: outputs cut in exactly the {e2ss['trips']} the Pi logged (trip reason `angle_implausible`), time to safe "
      f"within {_agree(e2ss)} us of the Pi's own figure; {_sens.replace(' ms', '')} ms median / max on the analyzer")
_det = [x["detected_after_ms"] for x in fs_]
claim("README.md", "lost angle: detection, loop, pulses", [E2S_CAP, E2S_RUN],
      f"jointd raised the flag {min(_det):.1f} to {max(_det):.1f} ms after the fault; {sum(x['missed'] for x in fs_)} missed deadlines; "
      f"at most {e2ss['survived_max_gap_ms']:.2f} ms between loop cycles; no servo pulse started while the outputs were off"
      if e2ss["pwm_pulses_while_off"] == 0 and e2ss["pwm_cuts"] == e2ss["trips"] else "(pulses)")
import re as _re
_h = open("include/angle_check.h").read()
_d = {n: int(_re.search(rf"#define\s+{n}\s+(\d+)", _h).group(1)) for n in
      ("ANGLE_RANGE_MARGIN_MDEG", "ANGLE_JUMP_FLOOR_MDEG", "ANGLE_MAX_RATE_MDEG_S", "ANGLE_TRIP_AFTER")}
_per = int(_re.search(r"#define UL_SAMPLE_PERIOD_NS (\d+)", open("include/ul_shm.h").read()).group(1))
claim("README.md", "lost angle: the check's limits", ["include/angle_check.h", "include/ul_shm.h"],
      f"a reading more than {_d['ANGLE_RANGE_MARGIN_MDEG'] // 1000} degrees outside the servo's 0-180 degree travel, or further from the "
      f"last plausible reading than {_d['ANGLE_JUMP_FLOOR_MDEG'] // 1000} degrees plus {_d['ANGLE_MAX_RATE_MDEG_S'] // 1000} degrees per "
      f"second of elapsed time, is not published, and {_d['ANGLE_TRIP_AFTER']} in a row ({_d['ANGLE_TRIP_AFTER'] * _per / 1e6:.1f} ms of readings)")
sys.path.insert(0, "tools")
import wirepull  # noqa: E402
WP = ("wirepull-qnx-real-20261213-173248.vcd.gz", "wirepull-qnx-real-20261213-173248.log")
wp = wirepull.analyze(R + WP[0], R + WP[1])
claim("README.md", "wire pull: stretches and trip", list(WP),
      f"jointd rejected {wp['episodes']} stretches of readings ({wp['out_of_range']} out of range, at about {wp['oor_lo']:.0f} degrees, "
      f"and {wp['jumps']} implausible jumps), {wp['rejected']} readings in all. The outputs were cut once (`{wp['last_trip']}`, the only trip), "
      f"no servo pulse started after the cut, and the loop missed {wp['missed']} deadlines"
      if wp["trips"] == 1 and wp["pulses_after_cut"] == 0 else "(changed)")
claim("README.md", "wire pull: readings that passed", WP[1],
      "jointd logged them as plausible again, at 7.4 and -0.9 degrees among others"
      if "angle plausible again (7.4 deg)" in open(R + WP[1]).read() and "angle plausible again (-0.9 deg)" in open(R + WP[1]).read() else "(changed)")
_i2c_r = [x for x in fr if x.get("target") == "i2c-dwc-rpi5"]
claim("README.md", "why QNX: bus driver", [FAULTS_REAL, E2R_CAP, E2R_RUN],
      f"On the real joint we crashed and froze it {len(_i2c_r)} times while the arm held: it was restarted each time and the outputs stayed on. "
      f"In the {e2rs['pwm_kept']} faults of that campaign that did not cut the outputs, the longest gap between two servo pulses on the "
      f"logic analyzer was {e2rs['pwm_kept_max_gap_ms']:.2f} ms" if not any(x["tripped"] for x in _i2c_r) and all(x["back_after_ms"] for x in _i2c_r) else "(changed)")
_pt = open(R + "pi-trace-qnx-20261206-142443.md").read()
claim("README.md", "why QNX: loopd at the client's priority", "pi-trace-qnx-20261206-142443.md",
      "the kernel trace shows loopd's thread at 20 while serving the advisor (its own priority) and at 50 for a priority-50 client"
      if "| ai_advisor (pid 153030709) | 20 sporadic | 20 fifo |" in _pt and "| 50 rr | 50 fifo |" in _pt else "(changed)")
claim("README.md", "why QNX: names", [CQ_A, CL_A],
      f"The sandboxed AI's attempt to register a new service name is refused on QNX (`{pq['claim a new service name']}`); on Linux the same "
      f"sandbox accepted it" if pl["claim a new service name"] == "ok" else "(changed)")

# Stated, with no results file behind them (where each was recorded):
UNBACKED = [
    ("docs/ai-real-joint.md", "the first servo held 90 degrees steadily again after resting for hours",
     "bench check on Dec 11 evening (3 s holds at 40, 75, 90 degrees), output not kept"),
    ("docs/comparison.md", "reading vcgencmd during the window raised the idle worst wake-up from 24-29 us to 50-53 us",
     "commit 1152a06 message only; the runs were not kept"),
    ("README.md", "a non-root process can neither set nor widen the priority subrange (EPERM)",
     "bench probe on QNX 8.0, Dec 9, recorded in commit a44d2a9's message; its program and output were not kept"),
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
