#!/bin/sh
# Hand I2C bus 1's driver, the BSP GPIO resource manager and the loop stack to
# our own slm (as root):
#   sh slm-start.sh            start it if it is not running
#   sh slm-start.sh --reload   stop it and everything it runs, then start it
#                              again from sp2k-slm.xml (after changing the file)
# The system's slm (/dev/slm-init) keeps everything else.
set -u
d=$(cd "$(dirname "$0")" && pwd)
. "$d/common.sh"
our_slm()  { pidin -F "%a %A" | awk '/slm -n \/dev\/sp2k\/slm/ && !/awk/ {print $1; exit}'; }
i2c1_pid() { pidin -F "%a %A" | awk '/i2c-dwc-rpi5 -p0x1f00074000/ && !/awk/ {print $1; exit}'; }
gpio_pid() { pidin -F "%a %A" | awk '/rpi_gpio -u/ && !/awk/ {print $1; exit}'; }

if [ "${1:-}" = --reload ]; then
  p=$(our_slm)
  [ -n "$p" ] && { echo "slm-start: stopping our slm (pid $p)"; kill -9 "$p"; }
  n=0; while [ -e /dev/sp2k/slm ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
fi
[ -e /dev/sp2k/slm ] && { echo "slm-start: our slm is already running"; exit 0; }

echo "slm-start: handing bus 1's driver, rpi_gpio and the stack to our slm"
p=$(i2c1_pid); [ -n "$p" ] && kill -9 "$p"
p=$(gpio_pid); [ -n "$p" ] && kill -9 "$p"
slay -f -Q watchdog loopd jointd control_loop ai_advisor 2>/dev/null
n=0; while { [ -e /dev/i2c1 ] || [ -e /dev/gpio ]; } && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
rm -f $SHM /tmp/sp2k-*.log
slm -n /dev/sp2k/slm -R 120/min -V "$d/sp2k-slm.xml" </dev/null >/tmp/sp2k-slm.log 2>&1 &
n=0; while [ ! -e /dev/shmem/sp2k_samples ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
sleep 1
slmctl -n /dev/sp2k/slm "listall -v"
