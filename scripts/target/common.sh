# Shared by the target scripts: start and stop the stack in the right order.
# Start order: watchdog (owns OE, safe from the first instant), loopd (setpoint,
# /dev/loop/*), jointd (samples), control_loop (maps all three at start).
d=$(cd "$(dirname "$0")" && pwd)
SHM="/dev/shmem/sp2k_samples /dev/shmem/sp2k_commands /dev/shmem/sp2k_supervisor /dev/shmem/sp2k_setpoint"

stack_start() { # [jointd args...]
  rm -f $SHM
  "$d"/watchdog -v & WD=$!
  sleep 0.5
  "$d"/loopd & LD=$!
  sleep 0.5
  "$d"/jointd "$@" & JD=$!
  sleep 0.5
  "$d"/control_loop & LOOP=$!
  sleep 1
}

stack_stop() {
  kill $LOOP $JD $LD $WD 2>/dev/null
  slay -f -Q jointd 2>/dev/null
  wait 2>/dev/null
  rm -f $SHM
}

stat() { printf '%-14s ' "$1"; "$d"/ulstat -1; }
arm() { echo 1 > /dev/loop/arm && echo "--> re-arm requested"; }
