#!/bin/sh
# What runs on the loop's core when the loop wakes late (QNX, as root, with
# no other stack running): the same stack and load as `compare-run.sh qnx load`,
# plus a wide kernel trace of a few seconds in the middle of the load.
#   sh wake-trace.sh [trace_seconds]        default 4
# Writes /tmp/wake.kev (trace, kernel-call class off to limit its own cost)
# and /tmp/wake-loop.json (ulreport: the loop's own record of the same
# stretch, so the trace's worst wake-ups can be checked against the loop's).
# Decode and summarise on the Mac: scripts/wake-trace.sh.
set -u
d=$(cd "$(dirname "$0")" && pwd)
[ "$(uname -s)" = QNX ] || { echo "wake-trace: QNX only (tracelogger)"; exit 1; }
tsecs=${1:-4}
load_secs=$((tsecs + 12))

for s in /dev/shm /dev/shmem; do rm -f $s/sp2k_samples $s/sp2k_commands $s/sp2k_supervisor $s/sp2k_setpoint 2>/dev/null; done
"$d"/watchdog > /tmp/wt-wd.log 2>&1 & WD=$!
sleep 0.3; "$d"/loopd > /tmp/wt-loopd.log 2>&1 & LD=$!
sleep 0.3; "$d"/jointd -f > /tmp/wt-jd.log 2>&1 & JD=$!
sleep 0.3; "$d"/control_loop > /tmp/wt-loop.log 2>&1 & LOOP=$!
LP=""
cleanup() { kill $LP $LOOP $JD $LD $WD 2>/dev/null; wait 2>/dev/null; }
trap cleanup EXIT
trap 'echo "== interrupted"; exit 1' INT TERM
sleep 1; "$d"/loopctl arm >/dev/null
sleep 5
sh "$d"/preflight.sh $LOOP qnx > /tmp/wt-preflight.txt || { cat /tmp/wt-preflight.txt; echo "== preflight failed"; exit 1; }

"$d"/fault_injector load "$load_secs" "$d" & LP=$!
sleep 5
rm -f /tmp/wake.kev
echo "clock before: $(vcgencmd measure_clock arm 2>&1) $(vcgencmd get_throttled 2>&1)"
"$d"/ulreport -S /tmp/wt-base.txt || exit 1
tracelogger -w -F 1 -k 64 -b 512 -n 0 -s "$tsecs" -f /tmp/wake.kev > /tmp/wt-tracelogger.log 2>&1
"$d"/ulreport -S /tmp/wt-end.txt || exit 1
wait $LP; LP=""
"$d"/ulreport -b /tmp/wt-base.txt -e /tmp/wt-end.txt -l wake-trace -p load > /tmp/wake-loop.json || exit 1
echo "clock after: $(vcgencmd measure_clock arm 2>&1) $(vcgencmd get_throttled 2>&1)"
sed 's/^/preflight /' /tmp/wt-preflight.txt
"$d"/ulstat -1
echo "wake-trace: $(ls -l /tmp/wake.kev | awk '{print $5}') bytes in /tmp/wake.kev"
tail -3 /tmp/wt-tracelogger.log
