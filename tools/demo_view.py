#!/usr/bin/env python3
"""Live display for filming the fault campaign on the real joint (run on the Mac).

    python3 tools/demo_view.py i2c1 2            # crash + freeze the I2C bus driver, 2 rounds
    python3 tools/demo_view.py control_loop 1    # kill the loop itself once
    python3 tools/demo_view.py detect 3          # hand trials: the AI advisor's alarms and HOLDs, live
    options: --host user@host   --capture FILE.vcd [--secs 90]  (logic analyzer, D0-D3 at 2 MHz)

Everything on screen is live: it runs the real campaign on the Pi
(`ONLY=<fault> fault-campaign.sh <rounds> real`) and, over a second connection,
reads `loopctl status` five times a second for the panel at the top. Each fault
line is the fault injector's own measurement, printed when it reports it; the
closing summary is computed from those lines. Nothing is replayed or invented.
`detect N` runs `detect-trials.sh N 0` (N hand trials, no clean round) and prints
each advisor event as the advisor writes it to its log on the Pi.
"""
import json
import re
import os
import shutil
import subprocess
import sys
import threading
import time

SSH = ["ssh", "-o", "BatchMode=yes", "-o", "LogLevel=ERROR", "-o", "MACs=hmac-sha2-256"]

C = {k: f"\x1b[{v}m" for k, v in dict(
    rst="0", b="1", dim="2", cyan="38;5;51", teal="38;5;37", green="38;5;46", red="38;5;196",
    mag="38;5;201", yel="38;5;226", grey="38;5;244", white="38;5;255", org="38;5;208").items()}

KIND = {"crash": ("CRASH", "SIGSEGV"), "freeze": ("FREEZE", "SIGSTOP 500 ms, then SIGKILL"), "kill": ("KILL", "SIGKILL")}
NAME = {"i2c-dwc-rpi5": "I2C BUS DRIVER  i2c-dwc-rpi5", "control_loop": "CONTROL LOOP  control_loop",
        "jointd": "JOINT DRIVER  jointd", "rpi_gpio": "GPIO MANAGER  rpi_gpio", "ai_advisor": "AI ADVISOR  ai_advisor"}

HUD_H = 9
lock = threading.Lock()
tele = {}          # latest loopctl status
rate = {"hz": None}
faults = []        # the injector's result lines
events = []        # advisor events (detect mode)
remote = []        # ssh sessions running remote_loop on the Pi
state = {"title": "", "done": False, "phase": "LINKING"}


ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")


def w(s):
    sys.stdout.write(s.replace("\n", "\r\n"))


def bar(deg, width):
    f = max(0, min(width, int(round(deg / 180.0 * width))))
    return C["cyan"] + "█" * f + C["grey"] + "░" * (width - f) + C["rst"]


def hud():
    cols = shutil.get_terminal_size((100, 30)).columns
    inner = cols - 6
    t = tele
    on = t.get("outputs") == "on"
    blink = int(time.time() * 2) % 2 == 0

    def row(text, _unused=None):
        pad = max(0, inner - len(ANSI.sub("", text)))
        return C["teal"] + " ║ " + C["rst"] + text + " " * pad + C["teal"] + "║" + C["rst"]

    title = f" QNX 8.0 · RASPBERRY PI 5 · ONE BOARD · {state['title']} "
    top = "═" * max(0, inner - len(title) - 2)
    lines = [C["teal"] + " ╔═" + C["b"] + C["cyan"] + title + C["rst"] + C["teal"] + top + "═╗" + C["rst"]]

    hz = f"{rate['hz']:.0f} Hz" if rate["hz"] else "--- Hz"
    loop_ok = t.get("pid", {}).get("control_loop") and t.get("cycles") is not None
    dot = (C["green"] + "●" if loop_ok else C["red"] + ("●" if blink else " ")) + C["rst"]
    s = f"CONTROL LOOP  {hz:>7}   cycles {t.get('cycles', 0):>12,}   missed {t.get('missed', 0)}   wake p99 {t.get('wake_p99_us', '-')} us"
    lines.append(row(f"{dot} " + C["white"] + s + C["rst"], 2 + len(s)))

    if on:
        o, ol = C["green"] + C["b"] + "ON  · driving the servo" + C["rst"], 23
    else:
        o = (C["red"] + C["b"] + ("SAFE · OUTPUTS CUT" if blink else "                  ") + C["rst"]
             + C["grey"] + f"   ({t.get('last_trip', '')})" + C["rst"])
        ol = 18 + 5 + len(t.get("last_trip", ""))
    lines.append(row(C["white"] + "OUTPUTS       " + C["rst"] + o, 14 + ol))

    pos = t.get("pos_mdeg", 0) / 1000.0
    bw = max(10, min(40, inner - 40))
    s1 = f"JOINT        {pos:6.1f}°  "
    s2 = f"  {t.get('current_ma', 0):4d} mA"
    lines.append(row(C["white"] + s1 + C["rst"] + bar(pos, bw) + C["yel"] + s2 + C["rst"], len(s1) + bw + len(s2)))

    sp = t.get("setpoint_mdeg", 0) / 1000.0
    s = f"SETPOINT     {sp:6.1f}°    safety: separate watchdog owns the output cut"
    lines.append(row(C["grey"] + s + C["rst"], len(s)))

    n = len(faults)
    miss = sum(f.get("missed") or 0 for f in faults)
    cut = sum(bool(f.get("tripped")) for f in faults)
    s = f"FAULTS INJECTED {n}   loop missed {miss}   outputs cut {cut}"
    if state.get("mode") == "detect":
        ra = sum(e.get("event") == "raised" for e in events)
        ho = sum(e.get("event") == "advice" and e.get("loopd") == "ok" for e in events)
        rf = sum(e.get("event") == "advice" and e.get("loopd") != "ok" for e in events)
        s = f"AI ADVISOR  alarms {ra}   advice taken by the loop {ho}   refused {rf}"
    ph = f"[ {state['phase']} ]"
    s_full = s + " " * max(2, inner - len(s) - len(ph)) + ph
    col = C["mag"] if state["phase"] not in ("COMPLETE",) else C["green"]
    lines.append(row(C["white"] + s + C["rst"] + " " * max(2, inner - len(s) - len(ph)) + col + C["b"] + ph + C["rst"],
                     len(s_full)))
    lines.append(C["teal"] + " ╚" + "═" * (inner + 1) + "╝" + C["rst"])
    lines.append("")
    with lock:
        w("\x1b7")
        for i, l in enumerate(lines[:HUD_H]):
            w(f"\x1b[{i + 1};1H\x1b[2K" + l)
        w("\x1b8")
        sys.stdout.flush()


def log(text):
    with lock:
        w(text + "\n")
        sys.stdout.flush()


def stamp():
    return C["grey"] + time.strftime("%H:%M:%S") + f".{int(time.time() * 1000) % 1000:03d}" + C["rst"]


def remote_loop(host, loop):
    """Run a never-ending shell loop on the Pi that stops when this script goes away.

    QNX's sshd keeps the session (and keeps reading its output) after the client has gone,
    so the loop would never see a failed write and would run on forever. Instead it runs in
    the background while `cat` waits on stdin: our end of stdin closes when this script
    exits (however it exits), the channel then reaches EOF, and the loop is killed.
    """
    cmd = f"{{ {loop} & L=$!; cat >/dev/null; kill $L; }}"
    p = subprocess.Popen(SSH + [host, cmd], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    remote.append(p)
    return p


def telemetry(host):
    p = remote_loop(host, "cd ul && while :; do ./loopctl status 2>/dev/null; perl -e 'select(undef,undef,undef,0.2)'; done")
    last = None
    for line in p.stdout:
        try:
            d = json.loads(line)
        except ValueError:
            continue
        now = time.monotonic()
        if last and d.get("cycles") and last[1] and d["cycles"] > last[1]:
            hz = (d["cycles"] - last[1]) / (now - last[0])
            rate["hz"] = hz if rate["hz"] is None else 0.7 * rate["hz"] + 0.3 * hz
        last = (now, d.get("cycles"))
        tele.clear()
        tele.update(d)
        if state["done"]:
            break
    p.terminate()


def painter():
    while not state["done"]:
        hud()
        time.sleep(0.1)


def type_line(text, color="cyan", delay=0.012):
    with lock:
        w(C[color])
        for ch in text:
            w(ch)
            sys.stdout.flush()
            time.sleep(delay)
        w(C["rst"] + "\n")
        sys.stdout.flush()


def fault_line(d):
    tgt = d.get("target") or d.get("fault")
    kind, sig = KIND.get(d.get("fault"), (str(d.get("fault", "?")).upper(), ""))
    log(f" {C['grey']}#{len(faults):02d}{C['rst']}  {C['mag']}{C['b']}▶ INJECT {C['rst']} {C['white']}{NAME.get(tgt, tgt)}{C['rst']}  "
        f"{C['org']}{kind}{C['rst']} {C['grey']}({sig}){C['rst']}")
    if d.get("error"):
        log(f"     {C['yel']}! not measured: {d['error']}{C['rst']}")
        return
    if d.get("tripped"):
        log(f"     {C['red']}{C['b']}■ SAFE   {C['rst']} watchdog cut the outputs in {C['b']}{d.get('time_to_safe_ms')} ms{C['rst']}"
            f"  {C['grey']}({d.get('trip_reason')}){C['rst']}")
    rec = d.get("recovery_ms")
    who = ("loop restarted by our slm" if d.get("loop_restarted")
           else f"restarted as pid {d['new_pid']}" if d.get("new_pid") else "back up")
    if rec is not None:
        log(f"     {C['green']}{C['b']}✔ RECOVER{C['rst']} {who} in {C['b']}{rec} ms{C['rst']}")
    if not d.get("tripped"):
        log(f"     {C['green']}{C['b']}✔ LOOP   {C['rst']} missed deadlines {C['b']}{d.get('missed')}{C['rst']}"
            f" in {d.get('cycles_across')} cycles across the fault · outputs {C['b']}{str(d.get('outputs_after', '')).upper()}{C['rst']}")
    else:
        if d.get("outputs_after") == "on":
            log(f"     {C['green']}{C['b']}✔ RE-ARM {C['rst']} outputs {C['b']}ON{C['rst']}")
        else:
            log(f"     {C['yel']}{C['b']}■ HOLD   {C['rst']} outputs stay {C['b']}SAFE{C['rst']} until re-armed: a restarted loop never re-arms itself")
    log("")


def advisor_feed(host):
    """Print each advisor event as it lands in the advisor's log (QNX tail has no -f here: poll)."""
    f = "/tmp/sp2k-ai_advisor.log"
    p = remote_loop(host, f"n=$(wc -l < {f}); while :; do m=$(wc -l < {f}); "
                          f"if [ $m -gt $n ]; then tail -n +$((n + 1)) {f} | head -n $((m - n)); n=$m; fi; sleep 0.1; done")
    for line in p.stdout:
        if state["done"]:
            break
        try:
            e = json.loads(line)
        except ValueError:
            continue
        if not isinstance(e, dict) or "event" not in e:
            continue
        e["_trial"] = state.get("trial") if state.get("in_trial") else None
        events.append(e)
        ev = e["event"]
        if ev == "raised":
            log(f"     {C['red']}{C['b']}⚠ ALARM  {C['rst']} {C['red']}{C['b']}{str(e.get('alarm', '')).upper()}{C['rst']}"
                f" at {e.get('pos_deg')}°  ·  drawing {C['b']}{e.get('current_ma'):.0f} mA{C['rst']},"
                f" normal here {e.get('expected_ma'):.0f} mA  {C['grey']}(z {e.get('z')}){C['rst']}")
        elif ev == "advice":
            ok = e.get("loopd") == "ok"
            sent = str(e.get("sent", ""))
            m = re.fullmatch(r"BACKOFF (-?[0-9.]+)", sent)
            if m:
                sent = f"BACKOFF {abs(float(m.group(1))):.1f}°"
            log(f"     {C['mag']}{C['b']}▶ ADVICE {C['rst']} {C['b']}{sent}{C['rst']} → control loop: "
                + (f"{C['green']}{C['b']}taken{C['rst']}" if ok else f"{C['yel']}{C['b']}refused ({e.get('loopd')}){C['rst']}"))
        elif ev == "cleared":
            log(f"     {C['green']}{C['b']}✔ CLEAR  {C['rst']} {e.get('alarm')} cleared at {e.get('pos_deg')}°")
    p.terminate()


def detect(host, trials):
    state["mode"] = "detect"
    state["phase"] = "TRIALS"
    type_line(f" ▸ AI advisor watching the joint's current  ·  {trials} trial(s): something held in the arm's path", "cyan")
    log("")
    threading.Thread(target=advisor_feed, args=(host,), daemon=True).start()
    time.sleep(1.0)
    p = subprocess.Popen(SSH + [host, f"cd ul && sudo -n sh detect-trials.sh {trials} 0"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    for line in p.stdout:
        line = line.rstrip("\n").strip()
        m = re.match(r"-- trial (\d+) of (\d+)", line)
        if m:
            state["trial"], state["in_trial"] = int(m.group(1)), False
            log("")
            log(f" {C['teal']}── TRIAL {m.group(1)} OF {m.group(2)} {'─' * 40}{C['rst']}")
            log(f"     {C['cyan']}{C['b']}▸ OBSTACLE{C['rst']} {C['cyan']}held in the joint's path by hand (about 100°){C['rst']}")
        elif line.startswith("moving to"):
            state["in_trial"] = True
            log(f"     {C['cyan']}{C['b']}▸ MOVE   {C['rst']} joint sent to 140°: it runs into the obstacle")
        elif line == "let go":
            state["in_trial"] = False
            log(f"     {C['cyan']}{C['b']}▸ LET GO {C['rst']} joint sent back to 40°")
        elif line.startswith("detect-trials: wrote"):
            log(f" {C['grey']}results file on the Pi: {line.split(' and ')[0].rsplit('/', 1)[-1]}{C['rst']}")
        elif re.fullmatch(r"[0-9. ]+", line) or line.startswith("==") or line.startswith("summarise"):
            continue
        elif line:
            log(f" {C['grey']}{line}{C['rst']}")
    p.wait()
    time.sleep(1.5)
    state["phase"] = "COMPLETE"
    caught = len({e["_trial"] for e in events if e.get("event") == "raised" and e.get("_trial")})
    other = sum(e.get("event") == "raised" and not e.get("_trial") for e in events)
    adv = [e for e in events if e.get("event") == "advice"]
    taken = sum(e.get("loopd") == "ok" for e in adv)
    holds = sum(str(e.get("sent")) == "HOLD" for e in adv)
    log("")
    log(f" {C['teal']}{'═' * 72}{C['rst']}")
    log(f" {C['b']}{C['green']} {caught} OF {trials} TRIALS RAISED AN ALARM  ·  ADVICE TAKEN {taken} OF {len(adv)}"
        f" ({holds} HOLD, {len(adv) - holds} BACKOFF)  ·  LOOP MISSED {tele.get('missed', 0)}{C['rst']}")
    if other:
        log(f" {C['yel']}{C['b']} {other} alarm(s) outside a trial's move{C['rst']}")
    log(f" {C['teal']}{'═' * 72}{C['rst']}")


def main():
    args = sys.argv[1:]
    host, capture, secs = "qnxuser@qnxpi.local", None, 90
    for opt in ("--host", "--capture", "--secs"):
        if opt in args:
            i = args.index(opt)
            val = args[i + 1]
            del args[i:i + 2]
            if opt == "--host":
                host = val
            elif opt == "--capture":
                capture = val
            else:
                secs = int(val)
    if len(args) != 2:
        sys.exit(__doc__)
    only, rounds = args[0], int(args[1])
    state["title"] = {"i2c1": "FAULT INJECTION: I2C BUS DRIVER", "control_loop": "FAULT INJECTION: THE LOOP ITSELF",
                      "detect": "AI ADVISOR: OBSTRUCTION ON THE REAL JOINT"}.get(only, f"FAULT INJECTION: {only.upper()}")

    rows = shutil.get_terminal_size((100, 30)).lines
    w("\x1b[2J\x1b[H\x1b[?25l")
    w("\n" * HUD_H)
    w(f"\x1b[{HUD_H + 1};{rows}r\x1b[{HUD_H + 1};1H")
    sys.stdout.flush()
    cap = None
    try:
        threading.Thread(target=telemetry, args=(host,), daemon=True).start()
        threading.Thread(target=painter, daemon=True).start()
        type_line(f" ▸ link {host.split('@')[-1]}  ·  ssh", "teal")
        t0 = time.time()
        while not tele and time.time() - t0 < 10:
            time.sleep(0.05)
        if not tele:
            log(f" {C['red']}no status from the Pi (is our slm running?){C['rst']}")
            return 1
        type_line(f" ▸ control loop up: {tele.get('cycles', 0):,} cycles, {tele.get('missed', 0)} missed  ·  outputs {tele.get('outputs', '?').upper()}", "teal")
        if capture:
            cap = subprocess.Popen(["sigrok-cli", "-d", "fx2lafw", "--config", "samplerate=2m", "--time", f"{secs}s",
                                    "-C", "D0,D1,D2,D3", "-O", "vcd", "-o", capture],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            type_line(f" ▸ logic analyzer recording outside the OS: timing pin, fault marker, OE, servo pulse ({secs} s)", "teal")
            time.sleep(2)
        if only == "detect":
            detect(host, rounds)
            time.sleep(2)
            hud()
            return 0
        state["phase"] = "INJECTING"
        type_line(f" ▸ inject: {only}, {rounds} round(s)  ·  the arm is live and holding", "cyan")
        log("")
        p = subprocess.Popen(SSH + [host, f"cd ul && sudo -n env ONLY={only} END_SAFE=1 SETTLE_S={6 if only == 'control_loop' else 1} sh fault-campaign.sh {rounds} real"],
                             stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
        k = 0
        for line in p.stdout:
            line = line.rstrip("\n")
            if line.startswith("-- round"):
                log(f" {C['teal']}── {line[3:].upper()} {'─' * 40}{C['rst']}")
            elif line.startswith("  ") and ": {" in line:
                # the campaign prints each result cut to 200 characters; read the full line it saved
                k += 1
                full = subprocess.run(SSH + [host, f"sed -n '{k}p' /tmp/fault-campaign.lines"], stdin=subprocess.DEVNULL,
                                      capture_output=True, text=True).stdout.strip()
                try:
                    d = json.loads(full)
                except ValueError:
                    log(f" {C['yel']}could not read result {k}: {line.strip()[:80]}{C['rst']}")
                    continue
                faults.append(d)
                fault_line(d)
            elif line.startswith("== ") and "wrote" in line:
                log(f" {C['grey']}results file on the Pi: {line.rsplit('/', 1)[-1]}{C['rst']}")
            elif line.startswith("== "):
                continue
            elif line.strip():
                log(f" {C['grey']}{line}{C['rst']}")
        p.wait()
        time.sleep(1.0)
        state["phase"] = "COMPLETE"
        n = len(faults)
        miss = sum(f.get("missed") or 0 for f in faults if not f.get("loop_restarted"))
        cut = [f for f in faults if f.get("tripped")]
        log(f" {C['teal']}{'═' * 60}{C['rst']}")
        if cut and len(cut) == n:
            tts = max(f.get("time_to_safe_ms") or 0 for f in cut)
            end = "OUTPUTS STAY SAFE" if all(f.get("outputs_after") == "safe" for f in cut) else "RE-ARMED"
            log(f" {C['b']}{C['green']} {n} OF {n} LOOP KILLS CAUGHT  ·  OUTPUTS SAFE WITHIN {tts} ms  ·  {end}{C['rst']}")
        else:
            log(f" {C['b']}{C['green']} {n} FAULTS  ·  {miss} MISSED DEADLINES  ·  OUTPUTS CUT {len(cut)} OF {n}{C['rst']}")
        log(f" {C['teal']}{'═' * 60}{C['rst']}")
        if cap:
            log(f" {C['grey']}logic analyzer: still recording, saving to {capture} …{C['rst']}")
            cap.wait()
            log(f" {C['grey']}logic analyzer: saved {capture}{C['rst']}")
        time.sleep(2)
        hud()
        return 0
    finally:
        state["done"] = True
        for p in remote:  # close stdin first: that is what stops the loop on the Pi
            try:
                p.stdin.close()
            except OSError:
                pass
        if cap and cap.poll() is None:
            cap.wait()
        rows = shutil.get_terminal_size((100, 30)).lines
        w(f"\x1b[r\x1b[{rows};1H\x1b[?25h")
        sys.stdout.flush()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        w("\x1b[r\x1b[?25h\n")
        sys.exit(130)
