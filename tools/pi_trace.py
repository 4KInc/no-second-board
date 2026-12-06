#!/usr/bin/env python3
"""Priority inheritance through loopd, from a QNX kernel trace.

    python3 tools/pi_trace.py <traceprinter output> [server_name]   (default loopd)

Reads traceprinter's text (tracelogger -w: thread events carry priority and
policy). For every message sent to the server process it prints: when (ms from
the trace start), the client (name, pid, its priority and policy at the time),
the priority and policy the server's thread ran at while handling it, and the
time from send to the server's reply. Policies: 1 FIFO, 2 round robin, 3 other,
4 sporadic.
"""
import re
import sys

POL = {"1": "fifo", "2": "rr", "3": "other", "4": "sporadic", "8": "idle"}
ev = re.compile(r"^t:0x([0-9a-f]+) CPU:(\d+) (\S+)\s+:(\S+)\s*(.*)$")


def main(path, server_name="loopd"):
    names, cps, t0 = {}, 54e6, None
    running = {}        # cpu -> (pid, tid, prio, policy)
    pending = {}        # server pid -> list of open requests
    rows = []
    last_pid = None
    in_name = False     # inside a PROCCREATE_NAME event's continuation lines
    server = None
    with open(path, errors="replace") as f:
        for line in f:
            if "TRACE_CYCLES_PER_SEC::" in line:
                cps = float(line.split("::")[1])
                continue
            s = line.strip()
            if in_name and s.startswith("pid:"):
                last_pid = s[4:]
                continue
            if in_name and s.startswith("name:") and last_pid:
                names[last_pid] = s[5:].rsplit("/", 1)[-1]
                if names[last_pid] == server_name:
                    server = last_pid
                last_pid = None
                in_name = False
                continue
            m = ev.match(line)
            if not m:
                continue
            last_pid = None
            in_name = False
            t, cpu, cls, kind, rest = int(m.group(1), 16), m.group(2), m.group(3), m.group(4), m.group(5)
            if t0 is None:
                t0 = t
            ms = (t - t0) / cps * 1e3
            kv = dict(re.findall(r"(\w+):(\S+)", rest))
            if kind in ("PROCCREATE_NAME", "PROCTHREAD_NAME"):
                in_name = kind == "PROCCREATE_NAME"  # pid and name come on the following lines
                continue
            if kind in ("THRUNNING", "THREADY", "THREPLY", "THRECEIVE") and "priority" in kv:
                if kind == "THRUNNING":
                    running[cpu] = (kv["pid"], kv["tid"], kv["priority"], POL.get(kv["policy"], kv["policy"]))
                if server and kv["pid"] == server and kind == "THRUNNING" and pending.get(server):
                    r = pending[server][-1]
                    if r["server_prio"] is None:
                        r["server_prio"] = f"{kv['priority']} {POL.get(kv['policy'], kv['policy'])}"
                continue
            if kind == "SND_MESSAGE" and server and kv.get("pid") == server:
                c = running.get(cpu, ("?", "?", "?", "?"))
                pending.setdefault(server, []).append({"ms": ms, "t": t, "client": c, "server_prio": None})
                continue
            if kind == "REPLY_MESSAGE" and server and running.get(cpu, ("",))[0] == server:
                lst = pending.get(server, [])
                for r in lst:
                    if r["client"][0] == kv.get("pid") and "reply_us" not in r:
                        r["reply_us"] = (t - r["t"]) / cps * 1e6
                        break
    server_runs = []
    for r in pending.get(server, []):
        rows.append(r)
    print(f"server: {server_name} (pid {server}), clock {cps / 1e6:.0f} MHz, {len(rows)} messages\n")
    print("| t (ms) | client | client priority | server thread ran at | send -> reply (us) |")
    print("|---:|---|---|---|---:|")
    for r in rows:
        pid, tid, pr, pol = r["client"]
        rep = f"{r['reply_us']:.1f}" if "reply_us" in r else "-"
        print(f"| {r['ms']:.1f} | {names.get(pid, '?')} (pid {pid}) | {pr} {pol} | {r['server_prio'] or '-'} | {rep} |")


if __name__ == "__main__":
    main(*sys.argv[1:])
