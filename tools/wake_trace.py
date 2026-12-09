#!/usr/bin/env python3
"""What delays the loop's wake-up, from a QNX kernel trace (scripts/wake-trace.sh).

    python3 tools/wake_trace.py <traceprinter output> [top_n]     default 10

The loop (control_loop, its priority-80 thread on core 3) is woken by a
periodic 2 ms timer. For every cycle in the trace this finds the time the loop
thread was made ready (THREADY) and started running on core 3 (THRUNNING).
Lateness is measured against the 2 ms grid fitted to the run (the earliest
wake-up in the trace = 0), so it is relative: add the loop's own minimum
wake-up for an absolute figure. Each late cycle is split into
  timer path: grid point -> loop thread ready (timer interrupt, kernel)
  dispatch:   ready -> running on core 3
and the events on core 3 in between are listed. Cycles that overlap a gap
where the trace dropped events on core 3 are left out and counted.
"""
import collections
import re
import sys

ev = re.compile(r"^t:0x([0-9a-f]+) CPU:(\d+) (\S+)\s+:(\S+)\s*(.*)$")
kv = re.compile(r"(\w+):(\S+)")


def main(path, top_n=10):
    cps = 54e6
    names, tnames = {}, {}   # pid -> process name, (pid, tid) -> thread name
    events = []          # (t, cpu, cls, name, fields)
    pending, kind = {}, None
    with open(path, errors="replace") as f:
        for line in f:
            if "TRACE_CYCLES_PER_SEC::" in line:
                cps = float(line.split("::")[1])
                continue
            m = ev.match(line)
            if not m:
                s = line.strip()
                for key in ("pid", "tid"):
                    if s.startswith(key + ":"):
                        pending[key] = s[len(key) + 1:]
                if s.startswith("name:") and "pid" in pending:
                    if kind == "PROCCREATE_NAME":
                        names[pending["pid"]] = s[5:].rsplit("/", 1)[-1]
                    elif kind == "PROCTHREAD_NAME" and "tid" in pending:
                        tnames[(pending["pid"], pending["tid"])] = s[5:]
                continue
            t, cpu, cls, name, rest = m.groups()
            pending, kind = {}, name
            events.append((int(t, 16), int(cpu), cls, name, dict(kv.findall(rest))))
    events.sort(key=lambda e: e[0])
    t0 = events[0][0]
    us = lambda c: (c - t0) / cps * 1e6  # noqa: E731

    loop_pid = next((p for p, n in names.items() if n == "control_loop"), None)
    if loop_pid is None:
        sys.exit("wake_trace: control_loop not in the trace's process names")
    loop_tid = collections.Counter(
        e[4].get("tid") for e in events
        if e[3] == "THRUNNING" and e[4].get("pid") == loop_pid and e[4].get("priority") == "80").most_common(1)[0][0]

    def label(f_):
        p_, t_ = f_.get("pid"), f_.get("tid")
        return f"{names.get(p_, p_)}/{tnames.get((p_, t_), t_)}"

    def is_loop(e):
        return e[4].get("pid") == loop_pid and e[4].get("tid") == loop_tid

    # trace gaps on core 3: from the last event before a DROPPED to the DROPPED
    gaps, last3 = [], None
    for e in events:
        if e[1] == 3:
            if e[3] == "DROPPED" and last3 is not None:
                gaps.append((last3, e[0]))
            last3 = e[0]

    # one wake per cycle: the first THREADY of the loop thread, then its THRUNNING on core 3
    wakes, ready = [], None
    for e in events:
        if not is_loop(e):
            continue
        if e[3] == "THREADY" and ready is None:
            ready = e
        elif e[3] == "THRUNNING" and e[1] == 3 and ready is not None:
            wakes.append((ready, e))
            ready = None
    if len(wakes) < 10:
        sys.exit(f"wake_trace: only {len(wakes)} loop wake-ups found")
    period = round(cps * 0.002)
    r0 = wakes[0][1][0]
    resid = [(w[1][0] - r0) - round((w[1][0] - r0) / period) * period for w in wakes]
    base = min(resid)
    rows = []
    for (rd, rn), res in zip(wakes, resid):
        grid = rn[0] - (res - base)
        dropped = any(a < rn[0] and b > grid - period // 20 for a, b in gaps)
        rows.append({"grid": grid, "ready": rd, "run": rn, "late_us": (res - base) / cps * 1e6,
                     "timer_us": (rd[0] - grid) / cps * 1e6, "dispatch_us": (rn[0] - rd[0]) / cps * 1e6,
                     "dropped": dropped})
    good = [r for r in rows if not r["dropped"]]
    span = us(events[-1][0])
    print(f"trace: {span / 1e6:.2f} s, {len(events):,} events, {len(gaps)} gaps on core 3; "
          f"control_loop pid {loop_pid} tid {loop_tid}")
    print(f"loop wake-ups: {len(rows)}, {len(rows) - len(good)} left out (overlap a gap)")
    lat = sorted(r["late_us"] for r in good)
    q = lambda p: lat[min(len(lat) - 1, int(p * len(lat)))]  # noqa: E731
    print(f"lateness vs the fitted grid (relative, earliest = 0): p50 {q(.5):.1f} us, p99 {q(.99):.1f} us, max {lat[-1]:.1f} us")
    tp = sorted(r["timer_us"] for r in good)
    dp = sorted(r["dispatch_us"] for r in good)
    print(f"timer path (grid -> ready): p50 {tp[len(tp) // 2]:.1f} us, max {tp[-1]:.1f} us; "
          f"dispatch (ready -> running): p50 {dp[len(dp) // 2]:.1f} us, max {dp[-1]:.1f} us")
    rcpu = collections.Counter(r["ready"][1] for r in good)
    print("loop thread made ready on CPU: " + ", ".join(f"{c}: {n}" for c, n in sorted(rcpu.items())))

    # every cycle: which processes ran on core 3 between the loop being ready and running
    idx, by = 0, collections.defaultdict(list)
    for r in good:
        while events[idx][0] < r["ready"][0]:
            idx += 1
        ran, j = set(), idx
        while events[j][0] < r["run"][0]:
            e = events[j]
            if e[1] == 3 and e[3] == "THRUNNING" and not is_loop(e):
                ran.add(names.get(e[4].get("pid"), e[4].get("pid")))
            j += 1
        r["ran"] = ran
        by[" + ".join(sorted(ran)) or "(nothing: loop ran first)"].append(r)
    print("\nwhat ran on core 3 between the loop being ready and running, all cycles:")
    print("  cycles  dispatch p50 / max us  lateness p50 / max us  ran")
    for k_, rs in sorted(by.items(), key=lambda kv_: -len(kv_[1])):
        d_ = sorted(x["dispatch_us"] for x in rs)
        l_ = sorted(x["late_us"] for x in rs)
        print(f"  {len(rs):6d}  {d_[len(d_) // 2]:8.1f} / {d_[-1]:6.1f}      {l_[len(l_) // 2]:8.1f} / {l_[-1]:6.1f}      {k_}")

    worst = sorted(good, key=lambda r: -r["late_us"])
    top = worst[:max(1, len(good) // 100)]
    who = collections.Counter()
    ints = collections.Counter()
    for r in top:
        for e in events:
            if e[0] < r["grid"] - period // 20:
                continue
            if e[0] > r["run"][0]:
                break
            if e[1] == 3 and e[3] == "THRUNNING" and not is_loop(e):
                who[(label(e[4]), e[4].get("priority"))] += 1
            if e[1] == 3 and e[3] == "INT_DELIVER":
                ints[e[4].get("intr_id")] += 1
    print(f"\nworst 1% ({len(top)} wake-ups): threads that ran on core 3 between 100 us before the grid point and the loop running")
    for (n, pr), c in who.most_common(12):
        print(f"  {c:4d}  {n} prio {pr}")
    print("  interrupts delivered on core 3 in the same stretch: " +
          (", ".join(f"{i} x{c}" for i, c in ints.most_common(8)) or "none"))

    print(f"\nworst {top_n}, events on core 3 (and the readying event) from the grid point to the loop running:")
    for r in worst[:top_n]:
        print(f"\n late {r['late_us']:.1f} us at {us(r['grid']) / 1e3:.3f} ms: timer path {r['timer_us']:.1f} us "
              f"(readied on CPU {r['ready'][1]}), dispatch {r['dispatch_us']:.1f} us")
        for e in events:
            if e[0] < r["grid"] - period // 50:
                continue
            if e[0] > r["run"][0]:
                break
            if e[1] == 3 or e is r["ready"]:
                f_ = e[4]
                who_ = label(f_) if "pid" in f_ else ""
                extra = " ".join(f"{k}:{v}" for k, v in f_.items() if k not in ("pid", "tid"))
                print(f"   {us(e[0]) - us(r['grid']):8.1f} us  CPU{e[1]} {e[3]:<14} {who_} {extra}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 10)
