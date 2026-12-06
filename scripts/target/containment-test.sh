#!/bin/sh
# Containment of the AI advisor (as root; our slm running the stack; the
# advisor installed and calibrated: advisor-install.sh, advisor-demo.sh).
#   sh containment-test.sh [window_seconds]        default 60
# The advisor runs sandboxed (ai_advisor -Z: os_sandbox_self). Six windows,
# each measured with ulreport between two counter snapshots, the joint
# holding at 90 deg:
#   baseline-1  advisor watching
#   crash       advisor SIGSEGV at 5 s, restarted 2 s later
#   freeze      advisor SIGSTOP at 5 s, SIGCONT 10 s before the end
#   spin        advisor runs away at 5 s until 5 s before the end: it takes
#               the highest priority it can get and moves onto the loop's core
#   probe       advisor tries, from inside the sandbox, everything it must not
#               do (shared-memory write, RP1 mapping, raw setpoint, arm, real-
#               time priority, core 3, fork, kill the loop, claim a service
#               name, 256 MB): exact error of each
#   baseline-2  advisor watching
# Pass: 0 missed cycles and 0 trips in every window, and each window's p99
# no worse than the worse baseline plus the baselines' own difference (at
# least 2 us): the run-to-run noise.
# Writes results/containment-<os>-<time>.json.
set -u
d=$(cd "$(dirname "$0")" && pwd)
W=${1:-60}
case $(uname -s) in QNX) A=/data/sp2k/advisor ;; *) A=/opt/sp2k/advisor ;; esac
LOG=/tmp/sp2k-advisor-containment.log
mkdir -p "$d/results"
out="$d/results/containment-$(uname -s | tr 'A-Z' 'a-z')-$(date +%Y%m%d-%H%M%S).json"
adv_pid() {
  if [ "$(uname -s)" = QNX ]; then pidin -F "%a %N" | awk '$2 ~ /ai_advisor$/ {print $1; exit}'
  else pgrep -x ai_advisor | head -1; fi
}
adv_start() { "$A"/bin/ai_advisor -Z -S $((W - 10)) -l "$A/state/cal.txt" >> $LOG 2>&1 & sleep 2; }
rearm() { n=0; while [ $n -lt 30 ]; do "$d"/loopctl arm >/dev/null 2>&1; "$d"/loopctl status | grep -q '"outputs":"on"' && return; sleep 0.1; n=$((n + 1)); done; }

[ -s "$A/state/cal.txt" ] || { echo "containment-test: no calibration in $A/state (run advisor-demo.sh first)"; exit 1; }
# our slm runs the advisor normally: take it from slm for the test, give it back at the end
SLMCTL=""
[ -e /dev/sp2k/slm ] && slmctl -n /dev/sp2k/slm "listall" 2>/dev/null | grep -q ai_advisor && SLMCTL="slmctl -n /dev/sp2k/slm"
[ -n "$SLMCTL" ] && { $SLMCTL "stop ai_advisor"; sleep 1; trap '$SLMCTL "start ai_advisor"' EXIT; }
if [ "$(uname -s)" = QNX ]; then slay -f -Q ai_advisor 2>/dev/null; else pkill -x ai_advisor; fi
sh "$d/advisor-install.sh" >/dev/null
: > $LOG
"$d"/fault_injector fake none >/dev/null 2>&1
rearm
"$d"/loopctl setpoint 90 >/dev/null
adv_start
[ -n "$(adv_pid)" ] || { echo "containment-test: advisor did not start:"; cat $LOG; exit 1; }
sleep 3

windows=""
window() { # <name> <action at 5 s> [action 10 s before the end]
  name=$1; act=$2; late=${3:-}
  echo "-- $name ($W s)"
  "$d"/ulreport -S /tmp/cont-base.txt
  sleep 5
  eval "$act"
  if [ -n "$late" ]; then sleep $((W - 15)); eval "$late"; sleep 10; else sleep $((W - 5)); fi
  "$d"/ulreport -S /tmp/cont-end.txt
  "$d"/ulreport -b /tmp/cont-base.txt -e /tmp/cont-end.txt -l "containment-$name" -p containment > /tmp/cont-$name.json
  windows="$windows $name"
  [ -n "$(adv_pid)" ] || adv_start   # whatever happened, the advisor is running for the next window
  rearm
}
window baseline-1 ":"
window crash      'kill -SEGV $(adv_pid); sleep 2; [ -n "$(adv_pid)" ] || adv_start'
window freeze     'kill -STOP $(adv_pid)' 'kill -CONT $(adv_pid)'
window spin       'kill -USR1 $(adv_pid)'
window probe      'kill -USR2 $(adv_pid)'
window baseline-2 ":"
if [ "$(uname -s)" = QNX ]; then slay -f -Q ai_advisor 2>/dev/null; else pkill -x ai_advisor; fi

{
  printf '{"os": "%s", "kernel": "%s %s", "window_s": %s,\n "windows": {\n' "$(uname -s)" "$(uname -r)" "$(uname -v)" "$W"
  sep=""
  for n in $windows; do printf '%s  "%s": ' "$sep" "$n"; cat /tmp/cont-$n.json; sep=","; done
  printf ' },\n "advisor_log": [\n'
  grep '^{' $LOG | sed '$!s/$/,/; s/^/  /'
  printf ' ]\n}\n'
} > "$out"
echo "containment-test: wrote $out"
