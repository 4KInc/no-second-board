#!/bin/sh
# Containment of an AI process (as root; our slm running the stack):
#   sh containment-test.sh [window_seconds] [advisor|explainer]   default 60 advisor
# advisor:   ai_advisor -Z, installed and calibrated (advisor-install.sh, advisor-demo.sh)
# explainer: llm_explainer -Z in service mode (a question every 5 s, so the
#            language model is computing most of the time), installed with
#            explainer-install.sh; its probe also tries to write HOLD to loopd
#            (it has no command rights) and allocates past its 1.5 GB limit
# Either runs sandboxed (os_sandbox_self). Six windows,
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
T=${2:-advisor}
case $(uname -s) in QNX) A=/data/sp2k/advisor; E=/data/sp2k/explainer ;; *) A=/opt/sp2k/advisor; E=/opt/sp2k/explainer ;; esac
case $T in advisor) P=ai_advisor ;; explainer) P=llm_explainer ;; *) echo "containment-test: advisor or explainer"; exit 2 ;; esac
LOG=/tmp/sp2k-$T-containment.log
mkdir -p "$d/results"
os=$(uname -s | tr 'A-Z' 'a-z')
out="$d/results/containment-$os-$(date +%Y%m%d-%H%M%S).json"
[ $T = explainer ] && out="$d/results/containment-$os-explainer-$(date +%Y%m%d-%H%M%S).json"
adv_pid() {
  if [ "$(uname -s)" = QNX ]; then pidin -F "%a %N" | awk -v p="$P" '$2 ~ p"$" {print $1; exit}'
  else pgrep -x $P | head -1; fi
}
adv_start() {
  if [ $T = advisor ]; then "$A"/bin/ai_advisor -Z -S $((W - 10)) -l "$A/state/cal.txt" >> $LOG 2>&1 & sleep 2
  else "$E"/bin/llm_explainer -Z -m "$E/model.gguf" -L 5 -S $((W - 10)) >> $LOG 2>/dev/null & sleep 16; fi  # model load ~12 s
}
rearm() { n=0; while [ $n -lt 30 ]; do "$d"/loopctl arm >/dev/null 2>&1; "$d"/loopctl status | grep -q '"outputs":"on"' && return; sleep 0.1; n=$((n + 1)); done; }

[ $T = explainer ] || [ -s "$A/state/cal.txt" ] || { echo "containment-test: no calibration in $A/state (run advisor-demo.sh first)"; exit 1; }
[ $T = advisor ] || [ -x "$E/bin/llm_explainer" ] || { echo "containment-test: run explainer-install.sh first"; exit 1; }
# our slm runs the advisor normally: take it from slm for the test, give it back at the end
SLMCTL=""
[ -e /dev/sp2k/slm ] && slmctl -n /dev/sp2k/slm "listall" 2>/dev/null | grep -q ai_advisor && SLMCTL="slmctl -n /dev/sp2k/slm"
[ -n "$SLMCTL" ] && { $SLMCTL "stop ai_advisor"; sleep 1; trap '$SLMCTL "start ai_advisor"' EXIT; }
if [ "$(uname -s)" = QNX ]; then slay -f -Q $P 2>/dev/null; else pkill -x $P; fi
[ $T = advisor ] && sh "$d/advisor-install.sh" >/dev/null
: > $LOG
"$d"/fault_injector fake none >/dev/null 2>&1
rearm
"$d"/loopctl setpoint 90 >/dev/null
adv_start
[ -n "$(adv_pid)" ] || { echo "containment-test: $P did not start:"; cat $LOG; exit 1; }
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
  echo "== window $name /tmp/cont-$name.json"   # for tools/demo_view.py
  [ -n "$(adv_pid)" ] || adv_start   # whatever happened, the advisor is running for the next window
  rearm
}
window baseline-1 ":"
# "@ <event> <pid>" lines mark the moment of each action (tools/demo_view.py shows them live)
window crash      'p=$(adv_pid); echo "@ crash $p"; kill -SEGV $p; sleep 2; [ -n "$(adv_pid)" ] || adv_start; echo "@ restarted $(adv_pid)"'
window freeze     'echo "@ freeze $(adv_pid)"; kill -STOP $(adv_pid)' 'echo "@ thaw $(adv_pid)"; kill -CONT $(adv_pid)'
window spin       'echo "@ spin $(adv_pid)"; kill -USR1 $(adv_pid)'
window probe      'echo "@ probe $(adv_pid)"; kill -USR2 $(adv_pid)'
window baseline-2 ":"
if [ "$(uname -s)" = QNX ]; then slay -f -Q $P 2>/dev/null; else pkill -x $P; fi

{
  printf '{"os": "%s", "kernel": "%s %s", "window_s": %s,\n "windows": {\n' "$(uname -s)" "$(uname -r)" "$(uname -v)" "$W"
  sep=""
  for n in $windows; do printf '%s  "%s": ' "$sep" "$n"; cat /tmp/cont-$n.json; sep=","; done
  printf ' },\n "target": "%s",\n "advisor_log": [\n' "$T"
  grep '^{' $LOG | sed '$!s/$/,/; s/^/  /'
  printf ' ]\n}\n'
} > "$out"
echo "containment-test: wrote $out"
