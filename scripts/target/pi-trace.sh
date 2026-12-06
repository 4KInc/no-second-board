#!/bin/sh
# Priority inheritance through loopd, captured with the QNX kernel trace (as
# root, QNX, our slm running the stack and the sandboxed ai_advisor):
#   sh pi-trace.sh            -> /tmp/pi.kev (3 s, wide events, no interrupt class)
# During the capture:
#   0.5 s  fake servo +40 mA load: the advisor (SCHED_SPORADIC 20) raises an
#          obstruction and writes HOLD to /dev/loop/advise
#   1.7 s  a root client at priority 50 reads /dev/loop/status
#   2.0 s  a root client at priority 50 writes HOLD
# loopd's own priority is 65; the trace shows the priority its thread runs at
# while serving each client. Decode on the host with the SDP's traceprinter,
# then: python3 tools/pi_trace.py <traceprinter output>   (scripts/pi-trace.sh does both)
set -u
d=$(cd "$(dirname "$0")" && pwd)
[ "$(uname -s)" = QNX ] || { echo "pi-trace: QNX only (tracelogger)"; exit 1; }
"$d"/loopctl arm >/dev/null 2>&1
"$d"/loopctl setpoint 90 >/dev/null
sleep 2
rm -f /tmp/pi.kev
tracelogger -w -F 2 -n 0 -s 3 -f /tmp/pi.kev > /tmp/pi-tracelogger.log 2>&1 &
TL=$!
sleep 0.5
"$d"/fault_injector fake load 40 >/dev/null
sleep 1.2
on -p 50 "$d"/loopctl status >/dev/null
sleep 0.3
on -p 50 "$d"/loopctl advise HOLD
wait $TL
"$d"/fault_injector fake none >/dev/null
"$d"/loopctl setpoint 90 >/dev/null
"$d"/loopctl arm >/dev/null 2>&1
echo "pi-trace: $(ls -l /tmp/pi.kev | awk '{print $5}') bytes in /tmp/pi.kev"
grep '"advice"' /tmp/sp2k-ai_advisor.log | tail -1
