#!/bin/sh
# Run on the Pi as root, before the I2C parts are wired: the whole stack with
# the fake servo, then every jointd fault once. Shows the latched safe state,
# re-arm with the ramp, and the torn-write test.
. "$(dirname "$0")/common.sh"
trap stack_stop INT TERM EXIT

stack_start -f
stat "started"           # outputs SAFE (start-up), joint at rest
arm; sleep 2; stat "armed +2s" # outputs ON, ref ramping from the joint toward 90 deg

for f in crash kill; do
  "$d"/fault_injector $f jointd; sleep 1; stat "$f jointd"
  "$d"/jointd -f & JD=$!;        sleep 1; stat "restarted"   # still SAFE: latched
  arm;                           sleep 1; stat "re-armed"
done

"$d"/fault_injector freeze jointd; sleep 1; stat "freeze jointd"
"$d"/fault_injector thaw jointd;   sleep 1; stat "thawed"
arm;                               sleep 1; stat "re-armed"

echo "--- torn-write test: jointd dies half way through a sample write"
"$d"/fault_injector kill jointd >/dev/null; sleep 0.2
"$d"/jointd -f -t 300 & JD=$!; sleep 1; stat "torn write"   # sample unreadable -> degraded, SAFE
"$d"/jointd -f & JD=$!;           sleep 1; stat "restarted"   # writer recovers the odd sequence
arm;                              sleep 1; stat "re-armed"

echo 45 > /dev/loop/setpoint; sleep 1; stat "setpoint 45"
echo "--- /dev/loop/status"; cat /dev/loop/status
