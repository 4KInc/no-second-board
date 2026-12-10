#!/bin/sh
# Does the AI advisor detect a hand on the joint? (as root, on the Pi, our slm
# running the stack with the advisor: slm-start.sh [--real]; outputs armed).
#   sh detect-trials.sh [trials] [clean_rounds]      default 10 trials, 2 clean rounds
# Run it where the operator can read the prompts (e.g. `ssh -t ...`): the
# trials need a hand at the arm.
#
# 1. clean: no hand. Each round: holds at 30, 90 and 150 deg, ramps 30 <-> 150
#    at 20 and 40 deg/s and steps 30 <-> 150 (the loop's own 60 deg/s limit).
#    Every alarm here is a false alarm, and the worst tracking error here sets
#    the obstruction onset threshold in tools/detect_trials.py.
# 2. trials: the joint rests at 40 deg; the operator puts a hand in its path
#    (around 100 deg); the joint is sent to 140 deg and runs into the hand;
#    6 s later the operator lets go and the joint is sent back to 40 (an
#    operator setpoint, which also ends the advisor's HOLD episode).
# Fake servo (jointd -f): no hand can stop it, so each trial puts a simulated
# wall at 100 deg in its path (fault_injector fake wall 100) and removes it at
# the let-go: a rehearsal of the pipeline, labelled fake in the file names.
# jointrec records every sample the whole time (pinned to core 0, read-only).
# Writes results/detect-<os>-<servo>-<time>.csv (the recording) and .log (phase
# marks on CLOCK_MONOTONIC, every advisor event, loopd's advise counters, the
# loop's counters). python3 tools/detect_trials.py <.log> summarises both.
set -u
d=$(cd "$(dirname "$0")" && pwd)
trials=${1:-10}; rounds=${2:-2}
[ -e /dev/sp2k/slm ] || { echo "detect-trials: our slm is not running (sh slm-start.sh [--real])"; exit 1; }
"$d"/loopctl status >/dev/null 2>&1 || { echo "detect-trials: loopd not answering"; exit 1; }
slmctl -n /dev/sp2k/slm "listall" 2>/dev/null | grep -q ai_advisor || { echo "detect-trials: ai_advisor is not in our slm"; exit 1; }
# jointd's own process line (a plain grep for "jointd -f" also matches the grep itself)
servo=real
case $(uname -s) in
QNX) pidin arg 2>/dev/null | awk '$2 ~ /(^|\/)jointd$/ && $3 == "-f" { f = 1 } END { exit !f }' && servo=fake ;;
*)   pgrep -a -x jointd | awk '$3 == "-f" { f = 1 } END { exit !f }' && servo=fake ;;
esac
case $(uname -s) in
QNX) pin() { on -C 0 "$@"; } ;;
*)   pin() { taskset -c 0 "$@"; } ;;
esac
stamp=$(date +%Y%m%d-%H%M%S)
mkdir -p "$d/results"
base="$d/results/detect-$(uname -s | tr 'A-Z' 'a-z')-$servo-$stamp"
out=$base.log
ALOG=/tmp/sp2k-ai_advisor.log
a0=$(cat $ALOG 2>/dev/null | wc -l)

say()  { echo "$*"; echo "# $*" >> "$out"; }
mark() { echo "mark $1 $("$d"/jointrec -t)" >> "$out"; }
sp()   { "$d"/loopctl setpoint "$1" >/dev/null || say "setpoint $1 refused"; }
rearm() { n=0; while [ $n -lt 30 ]; do "$d"/loopctl arm >/dev/null 2>&1; "$d"/loopctl status | grep -q '"outputs":"on"' && return 0; sleep 0.1; n=$((n + 1)); done; say "could not re-arm"; }
ramp() { # from to deg_per_s: setpoint stepped every 100 ms
  awk -v a="$1" -v b="$2" -v r="$3" 'BEGIN { s = (b > a) ? r / 10 : -r / 10; for (x = a; (s > 0) ? x < b : x > b; x += s) printf "%.2f\n", x; print b }' |
  while read -r x; do sp "$x"; sleep 0.1; done
}
count() { i=$1; while [ "$i" -gt 0 ]; do printf '%s.. ' "$i"; sleep 1; i=$((i - 1)); done; echo; }

: > "$out"
echo "os $(uname -sr)" >> "$out"
echo "servo $servo" >> "$out"
echo "trials $trials" >> "$out"
echo "clean_rounds $rounds" >> "$out"
rearm
sp 30; sleep 3

# recording: long enough for everything below, ended when we are done
secs=$((rounds * 75 + trials * 20 + 60))
pin "$d"/jointrec $secs > "$base.csv" 2> /tmp/detect-jointrec.err & JR=$!
stop_rec() { # by name too: on QNX `on` may be the parent of jointrec
  kill $JR 2>/dev/null
  slay -s SIGTERM -f -Q jointrec 2>/dev/null || pkill -TERM -x jointrec 2>/dev/null
  wait $JR 2>/dev/null; sleep 1
}
trap stop_rec EXIT
sleep 1

say "== clean: no hand on the joint, please ($rounds round(s), about $((rounds * 70)) s)"
mark clean_start
r=1
while [ $r -le "$rounds" ]; do
  for a in 30 90 150; do sp $a; sleep 3; done
  for rate in 20 40; do sp 30; sleep 3; ramp 30 150 $rate; ramp 150 30 $rate; done
  for i in 1 2; do sp 150; sleep 3; sp 30; sleep 3; done
  r=$((r + 1))
done
mark clean_end

say "== trials: put a hand in the joint's path when asked, let go when asked"
sp 40; sleep 3
t=1
while [ $t -le "$trials" ]; do
  rearm
  say "-- trial $t of $trials: hand in the path at about 100 deg now; the joint moves in"
  count 4
  [ $servo = fake ] && "$d"/fault_injector fake wall 100 >/dev/null
  mark "move_$t"
  sp 140
  say "   moving to 140 (hold it back) ..."
  sleep 6
  mark "release_$t"
  [ $servo = fake ] && "$d"/fault_injector fake none >/dev/null
  say "   let go"
  sleep 1
  sp 40
  sleep 4
  t=$((t + 1))
done
mark end
sp 90; sleep 2

stop_rec; trap - EXIT
echo "== jointrec" >> "$out"; cat /tmp/detect-jointrec.err >> "$out"
echo "== advisor" >> "$out"; tail -n +$((a0 + 1)) $ALOG >> "$out"
echo "== advise" >> "$out"; "$d"/loopctl advise >> "$out"
echo "== loop" >> "$out"; "$d"/ulstat -1 >> "$out"
echo "detect-trials: wrote $out and $base.csv"
echo "summarise on the Mac: python3 tools/detect_trials.py results/$(basename "$out")"
