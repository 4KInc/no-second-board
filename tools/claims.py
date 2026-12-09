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
        claim("README.md", f"timing: {mode} {p}", f, timing_row(f"`{mode}` {p}", LOADS[p], f))
for i, f in enumerate(LX_LLM, 1):
    claim("README.md", f"timing: linux-rt-tuned llm {i}", f, timing_row(f"`linux-rt-tuned` llm, run {i}", LLM_LOAD, f))
lx = [load(f) for f in LX_ALL]
claim("README.md", "Linux: cycles, no missed deadline", LX_ALL,
      f"No missed deadline in any Linux run ({sum(r['window']['cycles'] for r in lx):,} cycles in all)"
      if all(r["window"]["missed"] == 0 for r in lx) else "(missed)")
claim("README.md", "Linux: firmware clock 1500 MHz, no throttling", LX_ALL,
      "1500 MHz in every window by the firmware's own clock reading at its start and end, no throttling in any run"
      if all(r["thermal"]["arm_mhz_start"] == r["thermal"]["arm_mhz_end"] == 1500 and r["thermal"]["throttled_new"] == "0x0"
             for r in lx) else "(clock)")


def worst(fs):
    return sorted(load(f)["wake_us"]["max_bucket"] for f in fs)


tl, ql = worst([LX_TU["load"]]), worst(LOAD)
tm, qm = worst(LX_LLM), worst(LLM)
claim("README.md", "Linux vs QNX worst case under full load", [LX_TU["load"]] + LOAD,
      f"tuned PREEMPT_RT's worst wake-up under the full load was {tl[0]} us against QNX's {ql[0]}-{ql[-1]} us")
claim("README.md", "Linux vs QNX worst case, load and llm", [LX_TU["load"]] + LOAD + LX_LLM + LLM,
      f"{tl[0]} us under the full load against QNX's {ql[0]}-{ql[-1]} us, "
      f"{tm[0]}-{tm[-1]} us with the language model against {qm[0]}-{qm[-1]} us")
lower = all(worst([LX_TU[p]])[0] < worst([q])[0]
            for p, q in [("idle", IDLE), ("disk", "qnx-disk-20261206-220516.json"), ("mem", MEM)]) \
    and tl[-1] < ql[0] and tm[-1] < qm[0]
claim("README.md", "tuned Linux lower in every profile", LX_ALL + TIMING,
      "it was lower in every profile we ran" if lower else "(not lower)")
ul = worst([LX_RT["load"]])[0]
claim("README.md", "untuned Linux under full load", [LX_RT["load"]] + LOAD,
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
      f"As on QNX, the worst case is higher than in any 300 s window (QNX's soak: worst {sk['wake_us']['max_bucket']} us)"
      if ls_["wake_us"]["max_bucket"] > max(worst(list(LX_TU.values()) + LX_LLM)) else "(not higher)")
ti = load(LX_TU["idle"])
claim("README.md", "tuned core-3 interrupts", LX_TU["idle"],
      f"{ti['cpu3_irqs']:,} in the {ti['window']['cycles']:,}-cycle idle window")

# --- README: the AI's sandbox on both kernels
CL_A = "containment-linux-20261207-220114.json"
CL_E = "containment-linux-explainer-20261207-220723.json"


def same_p99(f):
    w = containment(f)
    ps = {v["wake_us"]["p99"] for v in w.values()}
    ok = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in w.values())
    return f"0 / 0 / {ps.pop()} us" if ok and len(ps) == 1 else "(varies)"


claim("README.md", "sandbox: advisor loop on both", [CONT_A2, CL_A],
      f"| Advisor: loop missed / trips / p99, all six windows | {same_p99(CONT_A2)} | {same_p99(CL_A)} |")
zero = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0
           for f in [CONT_E, CL_E] for v in containment(f).values())
claim("README.md", "sandbox: explainer loop on both", [CONT_E, CL_E],
      "| Explainer: loop missed / trips | 0 / 0 | 0 / 0 |" if zero else "(missed)")
pq, pl, pqe, ple = probe(CONT_A2), probe(CL_A), probe(CONT_E), probe(CL_E)
claim("README.md", "sandbox: HOLD", [CONT_E, CL_E],
      f"| Explainer sends `HOLD` | `{pqe['loopd write advise HOLD']}` | `{ple['loopd write advise HOLD']}` |")
claim("README.md", "sandbox: fork, kill, allocate", [CONT_A2, CL_A],
      f"| `fork`, kill the loop, allocate past its limit | `{pq['fork']}`, `{pq['kill control_loop']}`, `{pq['allocate 256 MB']}` "
      f"| `{pl['fork']}`, `{pl['kill control_loop']}`, `{pl['allocate 256 MB']}` |")
fifo = {k: v.split()[0] for k, v in pq.items() if k.startswith("SCHED_FIFO")}
lfifo = {v.split()[0] for k, v in pl.items() if k.startswith("SCHED_FIFO")}
claim("README.md", "sandbox: real-time priority", [CONT_A2, CL_A],
      f"| Real-time priority | allowed up to FIFO 63, below the loop's 80 | refused (`{lfifo.pop()}`) |"
      if fifo == {"SCHED_FIFO 62": "ok", "SCHED_FIFO 63": "ok", "SCHED_FIFO 64": "EPERM", "SCHED_FIFO 65": "EPERM"}
      and len(lfifo) == 1 else "(changed)")
claim("README.md", "sandbox: core 3", [CONT_A2, CL_A],
      f"| Move to the loop's core 3 | allowed | refused (`{pl['move to core 3']}`) |" if pq["move to core 3"] == "ok" else "(changed)")
WD = "claim the watchdog's name"
claim("README.md", "sandbox: taken name", [CONT_A2, CL_A],
      f"| Register a service name the stack uses (the watchdog's) | refused (`{pq[WD]}`) "
      f"| refused, only because it is taken (`{pl[WD]}`) |")
claim("README.md", "sandbox: new name", [CONT_A2, CL_A],
      f"| Register a new service name | refused (`{pq['claim a new service name']}`) | **accepted** |"
      if pl["claim a new service name"] == "ok" else "(changed)")

# --- README: results at a glance and the assessor's table
claim("README.md", "glance: soak", SOAK,
      f"**8 hours under memory load: 0 missed deadlines in {sk['window']['cycles']:,} cycles**" if sk["window"]["missed"] == 0 else "(missed)")
claim("README.md", "glance: faults", FAULTS,
      f"**{len(load(FAULTS)['faults'])} injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop itself): "
      f"**0 missed deadlines in the {len(survived)} the loop survived**" if sum(x["missed"] for x in survived) == 0 else "(missed)")
claim("README.md", "glance: outside the OS", [E2_CAP, E2_RUN],
      f"**Outputs cut in exactly the {e2s['trips']} faults that called for it**, and a logic analyzer outside the OS agrees with the Pi's "
      f"time to safe within {math.ceil(e2s['max_diff_us'] - 1e-6)} us" if e2s["trips_agree"] else "(trips disagree)")
claim("README.md", "glance: language model", LLM,
      "**A real language model generating text beside the loop: 0 missed** in three 300 s windows"
      if all(load(f)["window"]["missed"] == 0 for f in LLM) else "(missed)")
attempts = {k: v for k, v in probe(CONT_A2).items() if k != "scheduling restored"}
refused = [k for k, v in attempts.items() if v.startswith("E")]
allowed = sorted(k for k in attempts if k not in refused)
ok_by_design = allowed == ["SCHED_FIFO 62", "SCHED_FIFO 63", "move to core 3"]
a2_zero = all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in a2.values())
claim("README.md", "glance: sandbox", CONT_A2,
      f"**The AI's sandbox: 0 missed, 0 trips** while it crashes, freezes and spins at the highest priority it can get; "
      f"{len(refused)} of its {len(attempts)} forbidden actions refused, the other {len(allowed)} allowed by design"
      if a2_zero and ok_by_design else "(changed)")
claim("README.md", "glance: Linux comparison", [LX_TU["load"]] + LOAD,
      f"(76 us against QNX's {ql[0]}-{ql[-1]} us under full load)" if tl[0] == 76 else "(changed)")
claim("README.md", "table: AI timing", CONT_A2,
      f"| 0 missed, 0 trips in {len(a2)} windows of 60 s; p99 wake-up {a2['baseline-1']['wake_us']['p99']} us in every window, with and without a fault |"
      if a2_zero and len({v['wake_us']['p99'] for v in a2.values()}) == 1 else "(changed)")
drv = [x for x in load(FAULTS)["faults"] if x.get("target") in ("jointd", "i2c-dwc-rpi5", "rpi_gpio")]
claim("README.md", "table: driver faults", FAULTS, f"| {len(drv)} driver faults, {sum(x['missed'] for x in drv)} missed deadlines |")
claim("README.md", "table: sandbox probe", CONT_A2,
      f"| {len(refused)} of {len(attempts)} refused, each with its exact error; the other {len(allowed)} (FIFO 62 and 63" if ok_by_design else "(changed)")
ACCESS = "access-qnx-20261206-193332.json"
ap = load(ACCESS)["probe"]
acc, lim, rate = ap["access"], ap["advise_limits"], ap["advise_rate"]
claim("README.md", "table: access checks", ACCESS,
      f"| {sum(x['got'] == x['expected'] for x in acc)} of {len(acc)} access checks and {sum(x['got'] == x['expected'] for x in lim)} of {len(lim)} "
      f"command-limit checks as specified; a burst of {rate['sent']} requests: {rate['accepted']} accepted, {rate['EAGAIN']} `EAGAIN` |")
we = containment(CONT_E)
claim("README.md", "table: explainer", CONT_E,
      f"| 0 missed, 0 trips in {len(we)} windows; `HOLD` refused with `{pqe['loopd write advise HOLD']}` |"
      if all(v["window"]["missed"] == 0 and v["window"]["trips"] == 0 for v in we.values()) else "(missed)")
claim("README.md", "table: loop kill", FAULTS,
      f"| outputs cut within {max(x['time_to_safe_ms'] for x in k):.1f} ms, {sum(x['tripped'] for x in k)} of {len(k)} |")
lsw, qsw = ls_["window"], sk["window"]
claim("README.md", "degraded cycles, QNX vs Linux soak", [SOAK, LSOAK],
      f"{lsw['degraded']:,} of {lsw['cycles']:,} cycles ({100 * lsw['degraded'] / lsw['cycles']:.2f}%) in the tuned 8-hour soak, "
      f"against {qsw['degraded']:,} of {qsw['cycles']:,} ({100 * qsw['degraded'] / qsw['cycles']:.1f}%) in QNX's")
gen0 = next(b for b in load(BENCH) if not b["n_prompt"] and b["n_depth"] == 0)
claim("README.md", "llama.cpp generation rate", BENCH, f"at {gen0['avg_ts']:.2f} tokens per second of generation")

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
