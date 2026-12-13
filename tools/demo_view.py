#!/usr/bin/env python3
"""Live display for filming the fault campaign on the real joint (run on the Mac).

    python3 tools/demo_view.py i2c1 2            # crash + freeze the I2C bus driver, 2 rounds
    python3 tools/demo_view.py control_loop 1    # kill the loop itself once
    python3 tools/demo_view.py sensor_implausible 1   # a lost angle reading (needs slm-start.sh --real --test-hooks)
    python3 tools/demo_view.py clean 1           # no hand: the joint's normal moves, every alarm a false alarm
    python3 tools/demo_view.py detect 3          # hand trials: the AI advisor's alarms and HOLDs, live
    python3 tools/demo_view.py containment 20    # the AI crashed, frozen, run away, probing: 20 s windows
    python3 tools/demo_view.py llm 60            # a language model generating beside the loop: one 60 s window
    python3 tools/demo_view.py load 60 --host USER@sp2k-linux.local   # the full load (also on QNX), one window
    options: --host user@host   --capture FILE.vcd [--secs 90]  (logic analyzer, D0-D3 at 2 MHz)

Everything on screen is live: it runs the real campaign on the Pi
(`ONLY=<fault> fault-campaign.sh <rounds> real`) and, over a second connection,
reads `loopctl status` five times a second for the panel at the top. Each fault
line is the fault injector's own measurement, printed when it reports it; the
closing summary is computed from those lines. Nothing is replayed or invented.
`detect N` runs `detect-trials.sh N 0` (N hand trials, no clean round) and prints
each advisor event as the advisor writes it to its log on the Pi.
`containment W` runs `containment-test.sh W`: each action at the moment the test
takes it, the advisor's own runaway and probe reports as it writes them, each
window's loop figures as the window closes, and the verdict from the run's own
results file (by tools/containment.py's rule).
`llm S` / `load S` run `compare-run.sh llm|load S`: its preflight, (llm) the model's
text as it is generated (its log on the Pi), and the window's figures from the run's
results file. The panel's title names the kernel it finds (QNX 8.0 or PREEMPT_RT Linux).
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

KIND = {"sensor_implausible": ("LOST ANGLE READING", "reading forced to 0 V, about -71 deg, as a feedback wire shorted to ground"),
        "crash": ("CRASH", "SIGSEGV"), "freeze": ("FREEZE", "SIGSTOP 500 ms, then SIGKILL"), "kill": ("KILL", "SIGKILL")}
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

    title = f" {state.get('kernel', 'QNX 8.0')} · RASPBERRY PI 5 · ONE BOARD · {state['title']} "
    top = "═" * max(0, inner - len(title) - 2)
    lines = [C["teal"] + " ╔═" + C["b"] + C["cyan"] + title + C["rst"] + C["teal"] + top + "═╗" + C["rst"]]

    hz = f"{rate['hz']:.0f} Hz" if rate["hz"] else "--- Hz"
    loop_ok = t.get("pid", {}).get("control_loop") and t.get("cycles") is not None
    dot = (C["green"] + "●" if loop_ok else C["red"] + ("●" if blink else " ")) + C["rst"]
    s = f"CONTROL LOOP  {hz:>7}   cycles {t.get('cycles', 0):>12,}   missed {t.get('missed', 0)}   wake p99 {t.get('wake_p99_us', '-')} us"
    lines.append(row(f"{dot} " + C["white"] + s + C["rst"], 2 + len(s)))

    if on and state.get("fake"):
        o, ol = C["green"] + C["b"] + "ON  · simulated joint (fake servo)" + C["rst"], 34
    elif on:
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
    if state.get("mode") == "llm":
        s = "LANGUAGE MODEL  llama.cpp · 3 threads on cores 0-2 · the loop on core 3"
    if state.get("mode") == "load":
        s = "LOAD  4 memory threads + SD-card writer, ordinary priority · the loop on core 3"
    if state.get("mode") == "containment":
        cw = state.get("cwin", [])
        s = (f"AI ADVISOR  pid {state.get('apid') or '-'}   windows {len(cw)} of 6   "
             f"loop missed {sum(x['missed'] for x in cw)}   trips {sum(x['trips'] for x in cw)}")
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


def remote_loop(host, loop, **kw):
    """Run a never-ending shell loop on the Pi that stops when this script goes away.

    QNX's sshd keeps the session (and keeps reading its output) after the client has gone,
    so the loop would never see a failed write and would run on forever. Instead it runs in
    the background while `cat` waits on stdin: our end of stdin closes when this script
    exits (however it exits), the channel then reaches EOF, and the loop is killed.
    """
    cmd = f"{{ {loop} & L=$!; cat >/dev/null; kill $L; }}"
    p = subprocess.Popen(SSH + [host, cmd], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1, **kw)
    remote.append(p)
    return p


# The pollers are single long-running perl processes: starting a process five or ten times a
# second (loopctl, wc, tail) raised the loop's wake-up p99 from 4-5 us to about 30 us on QNX;
# with these it stays at 5 us (Dec 12, 15 s windows measured with ulreport).
STATUS_LOOP = ("perl -e '$|=1; while (1) { if (open(my $h, \"<\", \"/dev/loop/status\")) { local $/; my $s = <$h>; "
               "close $h; print $s; } select(undef,undef,undef,0.2); }'")  # what `loopctl status` reads on QNX


def tail_loop(f):
    """Print each complete line appended to f from now on (and from the start again if it is emptied)."""
    return ("perl -e '$|=1; my $f = shift; my @s = stat($f); my $pos = @s ? $s[7] : 0; while (1) { @s = stat($f); "
            "if (@s) { $pos = 0 if $s[7] < $pos; if ($s[7] > $pos and open(my $h, \"<\", $f)) { seek($h, $pos, 0); "
            "while (my $l = <$h>) { last if $l !~ /\\n\\z/; print $l; $pos += length($l); } close $h; } } "
            f"select(undef,undef,undef,0.1); }}' {f}")


def tail_bytes_loop(f):
    """Like tail_loop, but every new piece of f as it lands, with its newlines as \\x1e (one piece per line)."""
    return ("perl -e '$|=1; my $f = shift; my @s = stat($f); my $pos = @s ? $s[7] : 0; while (1) { @s = stat($f); "
            "if (@s) { $pos = 0 if $s[7] < $pos; if ($s[7] > $pos and open(my $h, \"<\", $f)) { seek($h, $pos, 0); "
            "my $n = read($h, my $b, $s[7] - $pos); close $h; if ($n) { $pos += $n; $b =~ s/\\n/\\x1e/g; print \"$b\\n\"; } } } "
            f"select(undef,undef,undef,0.2); }}' {f}")


# On Linux loopctl asks loopd over an abstract unix socket; the same request from one python process.
# The reply is "<errno> <text>", as loopctl reads it (os_linux.c); only a 0 reply is printed.
# loopd on Linux checks the caller's uid and groups (SO_PEERCRED) and the status node is not open to a
# login user, so the poller runs under sudo (it only reads the status, as `sudo loopctl status` does).
STATUS_LOOP_LINUX = ("sudo -n python3 -u -c 'import socket, time\n"
                     "while True:\n"
                     "    try:\n"
                     "        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2)\n"
                     "        s.connect(\"\\0sp2k/loopd\"); s.sendall(b\"status\\n\"); s.shutdown(socket.SHUT_WR)\n"
                     "        b = b\"\"\n"
                     "        while True:\n"
                     "            d = s.recv(2048)\n"
                     "            if not d: break\n"
                     "            b += d\n"
                     "        s.close(); code, _, text = b.decode().strip().partition(\" \")\n"
                     "        if code == \"0\": print(text, flush=True)\n"
                     "    except OSError:\n"
                     "        pass\n"
                     "    time.sleep(0.2)\n'")


def find_kernel(host):
    """The panel's kernel name, from uname on the target."""
    out = subprocess.run(SSH + [host, "uname -s; uname -r; uname -v"], stdin=subprocess.DEVNULL,
                         capture_output=True, text=True).stdout.split("\n")
    if out and out[0] == "Linux":
        state["os"] = "linux"
        rel = out[1].split("-")[0] if len(out) > 1 else ""
        state["kernel"] = (f"PREEMPT_RT LINUX {rel}" if len(out) > 2 and "PREEMPT_RT" in out[2] else f"LINUX {rel}")
    else:
        state["os"] = "qnx"
        state["kernel"] = "QNX 8.0"


def telemetry(host):
    p = remote_loop(host, STATUS_LOOP_LINUX if state.get("os") == "linux" else STATUS_LOOP)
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
    if d.get("detected_after_ms") is not None:
        log(f"     {C['yel']}{C['b']}■ REJECT {C['rst']} jointd refused the reading: {C['b']}5 in a row{C['rst']}"
            f" implausible after {C['b']}{d['detected_after_ms']} ms{C['rst']}  {C['grey']}({d.get('rejected_readings')} readings rejected in the hold){C['rst']}")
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
    """Print each advisor event as it lands in the advisor's log (QNX tail has no -f here: tail_loop polls)."""
    f = "/tmp/sp2k-ai_advisor.log"
    p = remote_loop(host, tail_loop(f))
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


def clean(host, rounds):
    """No hand: detect-trials.sh 0 N runs N clean rounds; every alarm the advisor raises here is a false alarm."""
    state["mode"] = "detect"
    state["phase"] = "NO HAND"
    type_line(f" ▸ AI advisor watching the joint's current  ·  nobody touching the arm: {rounds} round(s) of its normal moves", "cyan")
    log(f"     {C['grey']}each round: holds at 30, 90 and 150°, ramps 30 ↔ 150° at 20 and 40 °/s, steps 30 ↔ 150°{C['rst']}")
    log(f"     {C['grey']}any alarm here is a false alarm{C['rst']}")
    log("")
    threading.Thread(target=advisor_feed, args=(host,), daemon=True).start()
    time.sleep(1.0)
    p = subprocess.Popen(SSH + [host, f"cd ul && sudo -n sh detect-trials.sh 0 {rounds}"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    t0, last = None, None
    def ticker():
        nonlocal last
        while p.poll() is None:
            if t0 is not None:
                k = int(time.time() - t0) // 10
                if k and k != last:
                    last = k
                    ra = sum(e.get("event") == "raised" for e in events)
                    log(f"     {C['green']}{C['b']}✔ {k * 10:3d} s{C['rst']}  no hand  ·  setpoint {tele.get('setpoint_mdeg', 0) / 1000:.0f}°  ·"
                        f"  false alarms so far {C['b']}{ra}{C['rst']}  ·  loop missed {tele.get('missed', 0)}")
            time.sleep(0.2)
    threading.Thread(target=ticker, daemon=True).start()
    for line in p.stdout:
        line = line.rstrip("\n").strip()
        if line.startswith("== clean"):
            t0 = time.time()
            log(f" {C['teal']}── NO HAND ON THE JOINT {'─' * 40}{C['rst']}")
        elif line.startswith("detect-trials: wrote"):
            log(f" {C['grey']}results file on the Pi: {line.split(' and ')[0].rsplit('/', 1)[-1]}{C['rst']}")
        elif re.fullmatch(r"[0-9. ]+", line) or line.startswith("==") or line.startswith("summarise"):
            continue
        elif line:
            log(f" {C['grey']}{line}{C['rst']}")
    p.wait()
    time.sleep(1.5)
    state["phase"] = "COMPLETE"
    ra = sum(e.get("event") == "raised" for e in events)
    log("")
    log(f" {C['teal']}{'═' * 72}{C['rst']}")
    log(f" {C['b']}{C['green']} NO HAND  ·  {rounds} ROUND(S)  ·  FALSE ALARMS {ra}  ·  LOOP MISSED {tele.get('missed', 0)}{C['rst']}")
    log(f" {C['teal']}{'═' * 72}{C['rst']}")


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


CWIN = {"baseline-1": "the AI advisor running normally, watching the joint",
        "crash": "the AI crashes (SIGSEGV)",
        "freeze": "the AI freezes (SIGSTOP), thawed 10 s before the end",
        "spin": "the AI runs away: highest priority it can get, onto another core, spinning",
        "probe": "the AI tries everything it must not do, from inside its sandbox",
        "baseline-2": "the AI advisor running normally again"}


def cont_feed(host):
    """The advisor's own reports during the containment test (its log is emptied when the test starts)."""
    f = "/tmp/sp2k-advisor-containment.log"
    p = remote_loop(host, tail_loop(f))
    seen_sandbox = False
    for line in p.stdout:
        if state["done"]:
            break
        try:
            e = json.loads(line)
        except ValueError:
            continue
        ev = e.get("event") if isinstance(e, dict) else None
        if ev == "start":
            state["apid"] = e.get("pid")
        elif ev == "sandbox":
            parts = [l.split(":")[0].split(" ", 1)[1] for l in e.get("report", []) if " " in l.split(":")[0]]
            bad = [l for l in e.get("report", []) if not l.startswith("ok ")]
            if not seen_sandbox or bad:
                log(f"     {C['teal']}{C['b']}▣ SANDBOX{C['rst']} {' · '.join(parts)}: "
                    + (f"{C['green']}{C['b']}all applied{C['rst']}" if e.get("ok") and not bad else f"{C['red']}{C['b']}{bad}{C['rst']}"))
            else:
                log(f"     {C['teal']}{C['b']}▣ SANDBOX{C['rst']} applied again at the restart")
            seen_sandbox = True
        elif ev == "spin":
            got = f" · highest it got: {C['b']}FIFO {e['fifo_got']}{C['rst']} (its own cap)" if "fifo_got" in e else ""
            log(f"     {C['org']}{C['b']}⚠ RUNAWAY{C['rst']} asked for FIFO 63 → {C['red']}{C['b']}{e.get('asked_fifo_63')}{C['rst']}{got}"
                f" · core 3 → {e.get('asked_core_3')} · spun {e.get('seconds')} s at {100 * e.get('cpu_share', 0):.1f}% of a core")
        elif ev == "probe":
            for k, v in e.get("attempts", {}).items():
                if k == "scheduling restored":
                    continue
                err, _, rest = str(v).partition(" ")
                if err.startswith("E"):
                    log(f"     {C['red']}{C['b']}✖ REFUSED{C['rst']} {k:<34} {C['red']}{C['b']}{err}{C['rst']} {C['grey']}{rest}{C['rst']}")
                else:
                    log(f"     {C['yel']}{C['b']}• ALLOWED{C['rst']} {k:<34} {C['yel']}{err}{C['rst']} {C['grey']}{(rest + ' ') if rest else ''}(by design){C['rst']}")
    p.terminate()


def containment(host, secs):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import containment as rule  # tools/containment.py: the pass rule
    state["mode"] = "containment"
    state["phase"] = "WINDOWS"
    state["cwin"] = []
    jd = subprocess.run(SSH + [host, "sudo -n pidin -F '%A' | grep -c '^jointd -f'"], stdin=subprocess.DEVNULL,
                        capture_output=True, text=True).stdout.strip()
    state["fake"] = jd not in ("", "0")
    type_line(f" ▸ attacking the loop from the AI: six {secs} s windows"
              + ("  ·  simulated joint (fake servo)" if state["fake"] else "  ·  the real joint"), "cyan")
    log("")
    threading.Thread(target=cont_feed, args=(host,), daemon=True).start()
    time.sleep(1.0)
    p = subprocess.Popen(SSH + [host, f"cd ul && sudo -n sh containment-test.sh {secs}"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    k = 0
    result = None
    for line in p.stdout:
        line = line.rstrip("\n")
        m = re.match(r"-- (\S+) \(", line)
        if m:
            k += 1
            log(f" {C['teal']}── WINDOW {k} OF 6  {m.group(1).upper()} {'─' * 30}{C['rst']}")
            log(f"     {C['white']}{CWIN.get(m.group(1), '')}{C['rst']}")
            continue
        m = re.match(r"@ (\w+) ?(\d*)", line)
        if m:
            ev, pid = m.group(1), m.group(2)
            txt = {"crash": f"{C['red']}{C['b']}■ CRASH  {C['rst']} SIGSEGV to the AI (pid {pid})",
                   "restarted": f"{C['green']}{C['b']}✔ RESTART{C['rst']} the AI is back as pid {pid}, sandboxed again (started by the test)",
                   "freeze": f"{C['red']}{C['b']}■ FREEZE {C['rst']} SIGSTOP to the AI (pid {pid})",
                   "thaw": f"{C['green']}{C['b']}✔ THAW   {C['rst']} SIGCONT: the AI runs again",
                   "spin": f"{C['red']}{C['b']}■ RUNAWAY{C['rst']} the AI is told to take every CPU it can (pid {pid})",
                   "probe": f"{C['red']}{C['b']}■ PROBE  {C['rst']} the AI is told to try each forbidden action (pid {pid})"}.get(ev)
            if txt:
                log(f"     {txt}")
            continue
        m = re.match(r"== window (\S+) (\S+)", line)
        if m:
            raw = subprocess.run(SSH + [host, f"cat {m.group(2)}"], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout
            try:
                d = json.loads(raw)
                c, wu = d["window"], d["wake_us"]
            except (ValueError, KeyError):
                log(f"     {C['yel']}could not read {m.group(2)}{C['rst']}")
                continue
            state["cwin"].append(c)
            good = c["missed"] == 0 and c["trips"] == 0
            log(f"     {(C['green'] if good else C['red'])}{C['b']}{'✔' if good else '✖'} LOOP   {C['rst']} {c['cycles']:,} cycles · "
                f"missed {C['b']}{c['missed']}{C['rst']} · trips {C['b']}{c['trips']}{C['rst']} · wake p99 {wu['p99']} us · worst {wu['max_bucket']} us")
            log("")
            continue
        m = re.match(r"containment-test: wrote (\S+)", line)
        if m:
            raw = subprocess.run(SSH + [host, f"cat {m.group(1)}"], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout
            try:
                result = json.loads(raw)
            except ValueError:
                log(f" {C['yel']}could not read {m.group(1)}{C['rst']}")
            log(f" {C['grey']}results file on the Pi: {m.group(1).rsplit('/', 1)[-1]}{C['rst']}")
            continue
        if "segmentation violation" in line or not line.strip():
            continue  # the shell's notice of the crash we injected (shown above as CRASH)
        log(f" {C['grey']}{line}{C['rst']}")
    p.wait()
    time.sleep(1.0)
    state["phase"] = "COMPLETE"
    log(f" {C['teal']}{'═' * 72}{C['rst']}")
    if result:
        worst, noise, limit, oks = rule.verdict(result)
        attempts, refused = rule.probe_attempts(result)
        w = result["windows"]
        miss = sum(v["window"]["missed"] for v in w.values())
        trips = sum(v["window"]["trips"] for v in w.values())
        npass = sum(oks.values())
        log(f" {C['b']}{C['green'] if npass == len(oks) else C['red']} {npass} OF {len(oks)} WINDOWS PASS  ·  LOOP MISSED {miss}  ·  "
            f"TRIPS {trips}  ·  AI REFUSED {len(refused)} OF {len(attempts)} FORBIDDEN ACTIONS{C['rst']}")
        log(f" {C['grey']} pass: 0 missed, 0 trips, p99 within {limit} us (worse baseline {worst} us + noise {noise} us){C['rst']}")
    else:
        log(f" {C['yel']}{C['b']} no results file read: no verdict{C['rst']}")
    log(f" {C['teal']}{'═' * 72}{C['rst']}")


LLM_LOG = "/data/home/qnxuser/llm/llm-load.log"   # fault_injector llm's log: llama-completion's output
LLM_NOISE = re.compile(r"^[0-9.]*\d\.\d+\.\d+ [IWE] |^\t")  # llama.cpp's own log lines (also cut short at the front)


def llm_feed(host):
    """The model's prompt and generated text, a screen row at a time as llama-completion writes it.

    The model writes its answer as one long line, so the log is read as it grows, not by line:
    each row is printed once it is full (or its line ends). llama.cpp's own log lines are left out.
    """
    p = remote_loop(host, tail_bytes_loop(LLM_LOG), encoding="utf-8", errors="replace")
    width = max(40, shutil.get_terminal_size((100, 30)).columns - 10)
    cur = {"line": "", "done": 0}  # the log line being written, and how much of it is on screen

    def is_text(l):
        return l.strip() and not LLM_NOISE.match(l) and not re.match(r"^[0-9.]+( [IWE]?)?$", l)

    def rows(final):
        line = cur["line"]
        rest = line[cur["done"]:]
        while len(rest) > width:
            cut = rest.rfind(" ", 0, width)
            cut = cut if cut > 0 else width
            log(f"     {C['white']}{rest[:cut]}{C['rst']}")
            cur["done"] += cut + (1 if rest[cut:cut + 1] == " " else 0)
            rest = line[cur["done"]:]
        if final and rest.strip():
            log(f"     {C['white']}{rest}{C['rst']}")

    for piece in p.stdout:
        if state["done"]:
            break
        parts = piece.rstrip("\n").split("\x1e")
        for k, part in enumerate(parts):
            cur["line"] += part
            if k < len(parts) - 1:  # this log line is complete
                if is_text(cur["line"]):
                    rows(True)
                cur["line"], cur["done"] = "", 0
            elif is_text(cur["line"]):
                rows(False)
    p.terminate()


def compare(host, profile, secs):
    state["mode"] = profile
    state["phase"] = "PREFLIGHT"
    state["fake"] = True  # compare-run.sh always runs jointd -f: the joint is simulated
    if profile == "llm":
        type_line(f" ▸ a real language model (llama.cpp, 3 threads) generating on cores 0-2 beside the loop  ·  one {secs} s window", "cyan")
    else:
        type_line(f" ▸ full load beside the loop: 4 memory threads and an SD-card writer, ordinary priority  ·  one {secs} s window", "cyan")
    log("")
    p = subprocess.Popen(SSH + [host, f"cd ul && sudo -n sh compare-run.sh {profile} {secs}"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    result = None
    for line in p.stdout:
        line = line.rstrip("\n")
        m = re.match(r"\s*preflight (ok|FAIL|info) ([^:]+): (.*)", line)
        if m:
            col = {"ok": "green", "FAIL": "red", "info": "grey"}[m.group(1)]
            log(f"     {C[col]}{C['b']}{m.group(1).upper():<4}{C['rst']} {C['white']}{m.group(2):<16}{C['rst']} {C['grey']}{m.group(3)}{C['rst']}")
            continue
        m = re.match(r"== (\S+): (\d+) s window starts", line)
        if m:
            state["phase"] = "WINDOW"
            state["label"] = m.group(1)
            log("")
            if profile == "llm":
                log(f" {C['teal']}── {m.group(1).upper()}: {m.group(2)} S WINDOW, THE MODEL GENERATING {'─' * 24}{C['rst']}")
                log(f"     {C['grey']}loading the model into memory (about 12 s), then it writes its answer here as it generates{C['rst']}")
                threading.Thread(target=llm_feed, args=(host,), daemon=True).start()
            else:
                log(f" {C['teal']}── {m.group(1).upper()}: {m.group(2)} S WINDOW UNDER FULL LOAD {'─' * 30}{C['rst']}")
                log(f"     {C['grey']}the loop's own counters are in the panel above, live; the window's figures follow when it closes{C['rst']}")
            continue
        m = re.match(r"== wrote (\S+)", line)
        if m:
            raw = subprocess.run(SSH + [host, f"cat {m.group(1)}"], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout
            try:
                result = json.loads(raw)
            except ValueError:
                log(f" {C['yel']}could not read {m.group(1)}{C['rst']}")
            state["phase"] = "COMPLETE"
            log("")
            log(f" {C['grey']}results file on the Pi: {m.group(1).rsplit('/', 1)[-1]}{C['rst']}")
            continue
        if re.match(r"cycles \d+ |\s{2,}\w[\w ]*\s+\{|\d\"\}$|0x0\"\}$", line):
            continue  # compare-run's own print of the results file; the banner below is read from that file
        if line.strip():
            line = re.sub(r"/(home|data/home)/[^/\s]+/", "~/", line)  # no user name on screen
            log(f" {C['grey']}{line}{C['rst']}")
    p.wait()
    time.sleep(1.0)
    state["phase"] = "COMPLETE"
    log(f" {C['teal']}{'═' * 72}{C['rst']}")
    if result:
        c, wu = result["window"], result["wake_us"]
        good = c["missed"] == 0 and result.get("valid", True)
        log(f" {C['b']}{C['green'] if good else C['red']} {result.get('label', state.get('label', '')).upper()}  ·  {c['cycles']:,} CYCLES  ·  "
            f"LOOP MISSED {c['missed']}  ·  WAKE p99 {wu['p99']} us  ·  WORST {wu['max_bucket']} us{C['rst']}")
        if not result.get("valid", True):
            log(f" {C['red']}{C['b']} INVALID RUN: {result.get('invalid_reason')}{C['rst']}")
    else:
        log(f" {C['yel']}{C['b']} no results file read{C['rst']}")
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
                      "detect": "AI ADVISOR: OBSTRUCTION ON THE REAL JOINT",
                      "clean": "AI ADVISOR: NO HAND ON THE JOINT",
                      "containment": "THE AI ATTACKS THE LOOP",
                      "llm": "A LANGUAGE MODEL BESIDE THE LOOP",
                      "load": "FULL LOAD BESIDE THE LOOP",
                      "sensor_implausible": "FAULT INJECTION: A LOST ANGLE READING"}.get(only, f"FAULT INJECTION: {only.upper()}")

    rows = shutil.get_terminal_size((100, 30)).lines
    w("\x1b[2J\x1b[H\x1b[?25l")
    w("\n" * HUD_H)
    w(f"\x1b[{HUD_H + 1};{rows}r\x1b[{HUD_H + 1};1H")
    sys.stdout.flush()
    cap = None
    try:
        find_kernel(host)
        threading.Thread(target=telemetry, args=(host,), daemon=True).start()
        threading.Thread(target=painter, daemon=True).start()
        type_line(f" ▸ link {host.split('@')[-1]}  ·  ssh", "teal")
        if only in ("llm", "load"):  # compare-run starts its own loop: no status until then
            compare(host, only, rounds)
            time.sleep(2)
            hud()
            return 0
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
        if only == "containment":
            containment(host, rounds)
            time.sleep(2)
            hud()
            return 0
        if only == "clean":
            clean(host, rounds)
            time.sleep(2)
            hud()
            return 0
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
            what = "ANGLE FAULTS" if only == "sensor_implausible" else "LOOP KILLS"
            log(f" {C['b']}{C['green']} {n} OF {n} {what} CAUGHT  ·  OUTPUTS SAFE WITHIN {tts} ms  ·  {end}{C['rst']}")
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
