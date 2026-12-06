#!/bin/sh
# Functional smoke test of the whole stack, same script on QNX and Linux.
#   sh stack-smoke.sh        on the Pi (real RP1 pins, fake servo)
#   sh stack-smoke.sh -s     simulated GPIO (container, QEMU)
# Checks: arm, setpoint tracking, jointd crash -> safe, re-arm, loop freeze
# -> heartbeat trip, loopd crash leaves the loop running. Prints PASS/FAIL lines.
d=$(cd "$(dirname "$0")" && pwd)
SIM=${1:-}
fails=0
for s in /dev/shm /dev/shmem; do rm -f $s/sp2k_samples $s/sp2k_commands $s/sp2k_supervisor $s/sp2k_setpoint 2>/dev/null; done

# Simulated runs (containers, VMs) wake late by up to tens of ms: give the
# watchdog a 50 ms timeout there. On the Pi it keeps its 6 ms default.
WDT=""; [ -n "$SIM" ] && WDT="-t 50"
"$d"/watchdog $SIM $WDT -v > /tmp/smoke-wd.log 2>&1 & WD=$!
sleep 0.3; "$d"/loopd > /tmp/smoke-loopd.log 2>&1 & LD=$!
sleep 0.3; "$d"/jointd -f > /tmp/smoke-jd.log 2>&1 & JD=$!
sleep 0.3; "$d"/control_loop $SIM > /tmp/smoke-loop.log 2>&1 & LOOP=$!
sleep 1.5

js() { "$d"/loopctl status | sed -n "s/.*\"$1\":\"\{0,1\}\([^,\"}]*\).*/\1/p"; }
check() { if [ "$2" = 1 ]; then echo "PASS  $1"; else echo "FAIL  $1"; fails=$((fails+1)); fi; }

# 500 Hz on the Pi. With -s (a container or VM, often a 1 ms clock) only check
# that it runs: timing is measured on the real kernel, not here.
min=450; [ -n "$SIM" ] && min=200
c1=$(js cycles); sleep 1; c2=$(js cycles)
check "loop runs ($c1 -> $c2 cycles in 1 s, need >= $min)" $([ $((c2 - c1)) -ge $min ] && echo 1)
check "starts safe (outputs $(js outputs))" $([ "$(js outputs)" = safe ] && echo 1)

"$d"/loopctl arm; sleep 0.2
check "arm -> outputs $(js outputs)" $([ "$(js outputs)" = on ] && echo 1)

"$d"/loopctl setpoint 45; sleep 1.5
pos=$(js pos_mdeg)
check "setpoint 45 deg -> pos $pos mdeg" $([ $pos -gt 44000 ] && [ $pos -lt 46000 ] && echo 1)

# On a VM with a coarse clock the loop can miss the watchdog's 6 ms heartbeat
# timeout by itself (that trip is the watchdog doing its job), so re-arm right
# before the fault, and insist on the exact trip reason only on real hardware.
"$d"/loopctl arm; sleep 0.2
t0=$(js trips)
"$d"/fault_injector crash jointd $SIM >/dev/null; sleep 0.3
why=$(js last_trip)
ok_why=1; [ -z "$SIM" ] && [ "$why" != "loop requested safe" ] && ok_why=0
check "jointd crash -> outputs $(js outputs) ($why)" $([ "$(js outputs)" = safe ] && [ "$(js trips)" -gt "$t0" ] && [ $ok_why = 1 ] && echo 1)
"$d"/loopctl arm 2>/dev/null; sleep 0.2
check "re-arm refused while jointd is down (outputs $(js outputs))" $([ "$(js outputs)" = safe ] && echo 1)

"$d"/jointd -f >> /tmp/smoke-jd.log 2>&1 & JD=$!
sleep 0.5; "$d"/loopctl arm; sleep 0.2
check "jointd back, re-arm -> outputs $(js outputs)" $([ "$(js outputs)" = on ] && echo 1)

t0=$(js trips)
"$d"/fault_injector freeze control_loop $SIM >/dev/null; sleep 0.3
check "loop frozen -> outputs $(js outputs) ($(js last_trip))" $([ "$(js outputs)" = safe ] && [ "$(js last_trip)" = "heartbeat lost" ] && echo 1)
"$d"/fault_injector thaw control_loop $SIM >/dev/null; sleep 0.5
"$d"/loopctl arm; sleep 0.2
check "loop thawed, re-arm -> outputs $(js outputs)" $([ "$(js outputs)" = on ] && echo 1)

c1=$("$d"/ulstat -j | sed 's/.*"cycles":\([0-9]*\).*/\1/')
kill -SEGV $LD; sleep 1
c2=$("$d"/ulstat -j | sed 's/.*"cycles":\([0-9]*\).*/\1/')
o=$("$d"/ulstat -j | sed 's/.*"outputs":"\([a-z]*\)".*/\1/')
check "loopd crashed -> loop keeps running ($c1 -> $c2), outputs $o" $([ $((c2 - c1)) -ge $min ] && [ "$o" = on ] && echo 1)

echo "--- final"; "$d"/ulstat -1
kill $LOOP $JD $WD 2>/dev/null; wait 2>/dev/null
echo "--- watchdog log"; cat /tmp/smoke-wd.log
[ $fails = 0 ] && echo "stack-smoke: all passed" || echo "stack-smoke: $fails FAILED"
exit $fails
