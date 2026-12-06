#!/bin/sh
# Day-2 run on the Pi, before the I2C parts arrive: watchdog, loop and a fake
# jointd, then a kill of jointd every 10 s. Run as root (RP1 registers, FIFO
# priorities and mlockall need it). Ctrl-C stops everything.
#   sh ul-fake.sh          real RP1 GPIO (timing pin, OE, marker)
#   sh ul-fake.sh -s       simulated GPIO
d=$(dirname "$0")
sim=${1:-}
cleanup() { kill $LOOP $WD $JD 2>/dev/null; wait 2>/dev/null; rm -f /dev/shmem/unbreakable_loop; }
trap cleanup INT TERM EXIT
rm -f /dev/shmem/unbreakable_loop
"$d"/watchdog -v $sim & WD=$!
sleep 1
"$d"/control_loop $sim & LOOP=$!
sleep 1
"$d"/jointd -f & JD=$!
sleep 2
"$d"/ulstat -1
for i in 1 2 3; do
  sleep 10
  "$d"/fault_injector kill-jointd $sim
  sleep 3
  "$d"/ulstat -1
  "$d"/jointd -f & JD=$!
  sleep 2
  "$d"/ulstat -1
done
echo "--- live counters (Ctrl-C to stop) ---"
"$d"/ulstat
