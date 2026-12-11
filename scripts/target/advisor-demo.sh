#!/bin/sh
# The advisor end to end on the fake servo (as root; our slm running the stack
# with jointd -f; groups from advise-groups.sh):
#   sh advisor-demo.sh [--recal]
# With the real joint (slm-start.sh --real) it only calibrates.
# 1. installs ai_advisor and runs it as uid 5210 (calibrating first, with
#    advisor-calibrate.sh, if there is no saved calibration or --recal);
# 2. scenarios, each with a fake-servo fault from fault_injector:
#      clean    sweeps 30 <-> 150 deg, no fault (false alarms?)
#      wall     a rigid obstruction at 100 deg while moving 60 -> 140
#      load     +40 mA while holding at 90 (a hand on the arm)
#      power    the servo's supply lost while moving 30 -> 150
# 3. writes results/advisor-demo-<os>-<time>.log: every advisor event, every
#    fault time (CLOCK_MONOTONIC ns), loopd's advise counters, the setpoint and
#    position after each scenario and the loop's counters.
#    tools/advisor_demo.py summarises it.
set -u
d=$(cd "$(dirname "$0")" && pwd)
case $(uname -s) in
QNX) A=/data/sp2k/advisor; asadv() { on -u 5210:5202 "$@"; } ;;
*)   A=/opt/sp2k/advisor; asadv() { setpriv --reuid=5210 --regid=5202 --clear-groups "$@"; } ;;
esac
CAL=$A/state/cal.txt
LOG=/tmp/sp2k-advisor.log
mkdir -p "$d/results"
out="$d/results/advisor-demo-$(uname -s | tr 'A-Z' 'a-z')-$(date +%Y%m%d-%H%M%S).log"
say() { echo "$*"; echo "$*" >> "$out"; }
sp() { "$d"/loopctl setpoint "$1" >/dev/null; }
pos() { "$d"/loopctl status | sed 's/.*"pos_mdeg":\(-*[0-9]*\).*/\1/'; }
cur_sp() { "$d"/loopctl setpoint | tr -d '\n'; }
rearm() { n=0; while [ $n -lt 30 ]; do "$d"/loopctl arm >/dev/null 2>&1; "$d"/loopctl status | grep -q '"outputs":"on"' && return; sleep 0.1; n=$((n + 1)); done; }
fault() { "$d"/fault_injector fake "$@" | sed -n 's/.*at t=\([0-9]*\) ns.*/\1/p'; }
snap() { say "   setpoint $(cur_sp) deg, joint at $(pos) mdeg"; say "   advise $("$d"/loopctl advise | tr -d '\n')"; }

: > "$out"
say "== advisor demo, $(uname -sr), $(date)"
sh "$d/advisor-install.sh" >/dev/null
# our slm runs the advisor normally: take it from slm for the test, give it back at the end
SLMCTL=""
[ -e /dev/sp2k/slm ] && slmctl -n /dev/sp2k/slm "listall" 2>/dev/null | grep -q ai_advisor && SLMCTL="slmctl -n /dev/sp2k/slm"
# At exit this script's own advisor is stopped first, so only slm's runs (two advisors
# watching would both send advice to loopd).
[ -n "$SLMCTL" ] && { $SLMCTL "stop ai_advisor"; sleep 1; trap 'slay -f -Q ai_advisor 2>/dev/null || pkill -x ai_advisor 2>/dev/null; $SLMCTL "start ai_advisor"' EXIT; }
slay -f -Q ai_advisor 2>/dev/null || pkill -x ai_advisor 2>/dev/null
"$d"/fault_injector fake none >/dev/null
rearm
rm -f $LOG
if [ ! -s "$CAL" ] || [ "${1:-}" = --recal ]; then
  say "== calibrating (advisor-calibrate.sh, ~110 s)"
  asadv $A/bin/ai_advisor -c 120 -s $CAL > $LOG 2>&1 &
  sleep 1
  sh "$d/advisor-calibrate.sh" >/dev/null
  n=0; until grep -q '"calibrated"' $LOG || [ $n -ge 60 ]; do sleep 1; n=$((n + 1)); done
else
  asadv $A/bin/ai_advisor -l $CAL > $LOG 2>&1 &
  sleep 2
fi
grep -q '"calibrated"' $LOG || { say "advisor did not calibrate:"; cat $LOG >> "$out"; exit 1; }
say "   $(grep '"calibrated"' $LOG)"

# The scenarios below are fake-servo faults; on the real joint they would do nothing
# (jointd ignores them), so with the real joint this script only calibrates.
case $(uname -s) in
QNX) pidin arg 2>/dev/null | awk '$2 ~ /(^|\/)jointd$/ && $3 == "-f" { f = 1 } END { exit !f }' ;;
*)   pgrep -a -x jointd | awk '$3 == "-f" { f = 1 } END { exit !f }' ;;
esac || { say "== real joint: calibrated only (the scenarios need jointd -f)"; exit 0; }

scenario() { say "== $1"; say "   t_ns_start $(fault none)"; }

scenario clean
sp 30; sleep 3
for i in 1 2; do sp 150; sleep 3; sp 30; sleep 3; done
snap

scenario wall
sp 60; sleep 3
say "   fault wall 100 at t_ns $(fault wall 100)"
sp 140; sleep 5
snap
fault none >/dev/null; rearm

scenario load
sp 90; sleep 3
say "   fault load 40 at t_ns $(fault load 40)"
sleep 4
snap
fault none >/dev/null; rearm

scenario power
sp 30; sleep 3
say "   fault powerlost at t_ns $(fault powerlost)"
sp 150; sleep 3
snap
fault none >/dev/null; rearm
sp 90; sleep 2

say "== advisor log"
cat $LOG >> "$out"
say "== loop"
"$d"/loopctl status >> "$out"
say "== end $(fault none)"
echo "advisor-demo: wrote $out" ${SLMCTL:+"(slm's advisor takes over)"}
