#!/bin/sh
# Hand I2C bus 1's driver, the BSP GPIO resource manager and the loop stack to
# our own slm (as root):
#   sh slm-start.sh            start it if it is not running
#   sh slm-start.sh --reload   stop it and everything it runs, then start it
#                              again from sp2k-slm.xml (after changing the file)
#   add --real                 the real joint: jointd without -f (PCA9685, ADS1115,
#                              INA219 on /dev/i2c1). Needs jointcal's calibration
#                              file; refuses without it. sp2k-slm.xml stays the
#                              fake-servo config; --real starts a copy without -f.
#   add --test-hooks           with --real: run jointd_test (the test build, with
#                              the fault campaign's implausible-angle hook) in
#                              jointd's place. Production runs never use it.
# The system's slm (/dev/slm-init) keeps everything else.
set -u
d=$(cd "$(dirname "$0")" && pwd)
. "$d/common.sh"
our_slm()  { pidin -F "%a %A" | awk '/slm -n \/dev\/sp2k\/slm/ && !/awk/ {print $1; exit}'; }
i2c1_pid() { pidin -F "%a %A" | awk '/i2c-dwc-rpi5 -p0x1f00074000/ && !/awk/ {print $1; exit}'; }
gpio_pid() { pidin -F "%a %A" | awk '/rpi_gpio -u/ && !/awk/ {print $1; exit}'; }

RELOAD=0; REAL=0; HOOKS=0
for a in "$@"; do
  case $a in --reload) RELOAD=1 ;; --real) REAL=1 ;; --test-hooks) HOOKS=1 ;;
    *) echo "usage: slm-start.sh [--reload] [--real [--test-hooks]]"; exit 2 ;; esac
done
[ $HOOKS = 1 ] && [ $REAL = 0 ] && { echo "slm-start: --test-hooks needs --real"; exit 2; }
CFG="$d/sp2k-slm.xml"
if [ $REAL = 1 ]; then
  CAL=$d/joint.cal   # JOINT_CAL_PATH_DEFAULT (include/joint_hw.h)
  [ -s "$CAL" ] || { echo "slm-start: --real needs $CAL: run jointcal first (stack stopped)"; exit 1; }
  CFG=/tmp/sp2k-slm-real.xml
  awk '/<SLM:component name="jointd">/ { j = 1 } j && /<SLM:args>-f<\/SLM:args>/ { j = 0; next } /<\/SLM:component>/ { j = 0 } { print }' \
    "$d/sp2k-slm.xml" > "$CFG"
  grep -q '<SLM:args>-f</SLM:args>' "$CFG" && { echo "slm-start: could not remove jointd -f"; exit 1; }
  echo "slm-start: real joint (jointd without -f, calibration $CAL)"
  if [ $HOOKS = 1 ]; then
    [ -x "$d/jointd_test" ] || { echo "slm-start: $d/jointd_test is missing (deploy it)"; exit 1; }
    sed 's#<SLM:command>/data/home/qnxuser/ul/jointd</SLM:command>#<SLM:command>/data/home/qnxuser/ul/jointd_test</SLM:command>#' \
      "$CFG" > "$CFG.t" && mv "$CFG.t" "$CFG"
    grep -q 'ul/jointd_test<' "$CFG" || { echo "slm-start: could not switch to jointd_test"; exit 1; }
    echo "slm-start: TEST BUILD jointd_test in jointd's place (implausible-angle hook)"
  fi
fi
if [ $RELOAD = 1 ]; then
  p=$(our_slm)
  [ -n "$p" ] && { echo "slm-start: stopping our slm (pid $p)"; kill -9 "$p"; }
  n=0; while [ -e /dev/sp2k/slm ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
fi
[ -e /dev/sp2k/slm ] && { echo "slm-start: our slm is already running"; exit 0; }

echo "slm-start: handing bus 1's driver, rpi_gpio and the stack to our slm"
p=$(i2c1_pid); [ -n "$p" ] && kill -9 "$p"
p=$(gpio_pid); [ -n "$p" ] && kill -9 "$p"
slay -f -Q watchdog loopd jointd jointd_test control_loop ai_advisor 2>/dev/null
n=0; while { [ -e /dev/i2c1 ] || [ -e /dev/gpio ]; } && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
rm -f $SHM /tmp/sp2k-*.log
slm -n /dev/sp2k/slm -R 120/min -V "$CFG" </dev/null >/tmp/sp2k-slm.log 2>&1 &
n=0; while [ ! -e /dev/shmem/sp2k_samples ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
sleep 1
slmctl -n /dev/sp2k/slm "listall -v"
