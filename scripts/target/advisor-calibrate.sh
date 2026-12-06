#!/bin/sh
# Drive the calibration sweep for ai_advisor (as root or an sp2k-op member,
# stack armed). Start the advisor first, e.g.
#   on -u 5210:5202 /data/sp2k/advisor/bin/ai_advisor -c 150 -s /data/sp2k/advisor/state/cal.txt &
# then: sh advisor-calibrate.sh   (Linux: setpriv or sudo -u, /opt/sp2k/advisor)
# 1. holds 2 s at every 10 deg bin centre (5..175), 2. sweeps 10 <-> 170 deg
#    twice at 20 and 40 deg/s (setpoint stepped every 100 ms) and at 60 deg/s
#    (the loop's own reference limit), 3. returns to 90 deg.
# About 140 s. The setpoint is the only thing written; the advisor just watches.
set -u
d=$(cd "$(dirname "$0")" && pwd)
sp() { "$d"/loopctl setpoint "$1" >/dev/null || { echo "advisor-calibrate: setpoint $1 refused"; exit 1; }; }
ramp() { # from to deg_per_s
  awk -v a="$1" -v b="$2" -v r="$3" 'BEGIN { s = (b > a) ? r / 10 : -r / 10; for (x = a; (s > 0) ? x < b : x > b; x += s) printf "%.2f\n", x; print b }' |
  while read -r x; do sp "$x"; sleep 0.1; done
}
echo "advisor-calibrate: holds"
sp 5; sleep 3
b=5
while [ $b -le 175 ]; do sp $b; sleep 2; b=$((b + 10)); done
for r in 20 40; do
  echo "advisor-calibrate: sweeps at $r deg/s"
  sp 10; sleep 3
  for i in 1 2; do ramp 10 170 $r; ramp 170 10 $r; done
done
echo "advisor-calibrate: sweeps at 60 deg/s"
for i in 1 2; do sp 170; sleep 3.5; sp 10; sleep 3.5; done
sp 90
echo "advisor-calibrate: done"
