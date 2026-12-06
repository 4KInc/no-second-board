#!/bin/sh
# The SLM restart chain on the Pi (as root):
#
#   sh ~qnxuser/ul/slm-chain.sh
#
# 1. Hands I2C bus 1's driver and the loop stack to our own slm.
# 2. Under live I2C traffic: kills the driver (slm restarts it), freezes the
#    driver (the client's hang guard kills it, slm restarts it), and kills
#    jointd and control_loop (slm restarts them; the watchdog latches safe).
# 3. Leaves our slm running; `slmctl -n /dev/sp2k/slm "listall"` shows it.
set -u
d=$(cd "$(dirname "$0")" && pwd)
. "$d/common.sh"
CTL="slmctl -n /dev/sp2k/slm"

drv_pid() { pidin -F "%a %A" | awk '/i2c-dwc-rpi5 -p0x1f00074000/ && !/awk/ {print $1; exit}'; }
pid_of() { pidin -F "%a %N" | awk -v p="$1" '$2 == p {print $1; exit}'; }   # slm runs them by bare name
wait_new() { # <old pid> <pid function args...>: wait up to 5 s for a different pid
  old=$1; shift; n=0
  while [ $n -lt 500 ]; do new=$("$@"); [ -n "$new" ] && [ "$new" != "$old" ] && { echo "$new"; return; }; sleep 0.01; n=$((n + 1)); done
  echo none
}

# --- 1. hand over
if [ ! -e /dev/sp2k/slm ]; then
  echo "slm-chain: handing bus 1's driver and the stack to our slm"
  p=$(drv_pid); [ -n "$p" ] && kill -9 "$p"
  slay -f -Q watchdog loopd jointd control_loop 2>/dev/null
  rm -f $SHM /tmp/sp2k-*.log
  slm -n /dev/sp2k/slm -R 120/min -V "$d/sp2k-slm.xml" </dev/null >/tmp/sp2k-slm.log 2>&1 &
  n=0; while [ ! -e /dev/shmem/sp2k_samples ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
  sleep 1
fi
$CTL "listall -v"
arm; sleep 1; stat "armed"

# --- 2. faults under traffic
"$d/i2c_traffic" -n 40 -p 1000 -t 20 -g 50 >/tmp/slm-chain-i2c.log 2>&1 &
TP=$!
sleep 3

p=$(drv_pid); echo; echo "== SIGKILL the I2C driver (pid $p)"
kill -9 "$p"; echo "   slm restarted it as pid $(wait_new "$p" drv_pid)"
sleep 3

p=$(drv_pid); echo "== SIGSTOP the I2C driver (pid $p): only the hang guard can end this"
kill -STOP "$p"; echo "   new driver pid $(wait_new "$p" drv_pid)"
sleep 3

for comp in jointd control_loop; do
  p=$(pid_of "$comp")
  echo "== SIGSEGV $comp (pid $p)"
  "$d/fault_injector" crash "$p" >/dev/null
  echo "   slm restarted it as pid $(wait_new "$p" pid_of "$comp")"
  sleep 2; stat "after $comp"
  arm; sleep 1; stat "re-armed"
done

wait "$TP"
echo; echo "--- I2C client (/tmp/slm-chain-i2c.log)"
grep -v "^t=" /tmp/slm-chain-i2c.log; tail -1 /tmp/slm-chain-i2c.log
echo; $CTL "listall -v"
