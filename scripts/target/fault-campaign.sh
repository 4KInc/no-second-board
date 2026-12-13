#!/bin/sh
# Fault campaign (as root, on the Pi, with our slm running: slm-start.sh):
#   sh fault-campaign.sh [repeats] [fake|real]      default 10 of each fault, fake servo
#   ONLY=i2c1 sh fault-campaign.sh 10 real          only the faults whose label contains "i2c1"
#   END_SAFE=1 ...                                  do not re-arm after the last fault (a loop kill
#                                                   then ends with the outputs off, as the loop left them)
#   SETTLE_S=6 ...                                  seconds armed before each fault (default 1)
#   ONLY=sensor_implausible sh fault-campaign.sh 10 real
#                                                   the implausible-angle fault alone; it needs the
#                                                   test build (slm-start.sh --reload --real --test-hooks)
# Each fault is one `fault_injector fault ...` call: marker pin toggled, the
# signal sent (a freeze is held 500 ms and then ended with SIGKILL, because
# nothing restarts a hung process by itself), then the death, the restart by
# slm, the watchdog's trip time and the loop's missed cycles are measured on
# CLOCK_MONOTONIC. Between faults the outputs are re-armed and the stack
# settles. Writes results/faults-<os>-<servo>-<time>.json; tools/faults.py
# turns it into the README table.
#
# Faults (QNX): jointd crash and freeze; I2C bus 1 driver crash and freeze;
# rpi_gpio (BSP GPIO resource manager) crash; control_loop kill; ai_advisor
# (sandboxed, run by our slm) crash and freeze; and, only when jointd is the test
# build jointd_test, an implausible angle reading (jointd sensor_implausible).
set -u
d=$(cd "$(dirname "$0")" && pwd)
reps=${1:-10}; servo=${2:-fake}
CTL="slmctl -n /dev/sp2k/slm"
[ -e /dev/sp2k/slm ] || { echo "fault-campaign: our slm is not running (sh slm-start.sh)"; exit 1; }
i2c1_pid() { pidin -F "%a %A" | awk '/i2c-dwc-rpi5 -p0x1f00074000/ && !/awk/ {print $1; exit}'; }
gpio_pid() { pidin -F "%a %A" | awk '/rpi_gpio -u/ && !/awk/ {print $1; exit}'; }
adv_pid()  { pidin -F "%a %N" | awk '$2 ~ /ai_advisor$/ {print $1; exit}'; }
hooks_on() { pidin -F "%a %N" | awk '$2 ~ /jointd_test$/ {f = 1} END {exit !f}'; }

rearm() { # until outputs are on, up to 3 s
  n=0
  while [ $n -lt 30 ]; do
    "$d"/loopctl arm >/dev/null 2>&1
    "$d"/loopctl status 2>/dev/null | grep -q '"outputs":"on"' && return 0
    sleep 0.1; n=$((n + 1))
  done
  return 1
}

mkdir -p "$d/results"
out="$d/results/faults-$(uname -s | tr 'A-Z' 'a-z')-$servo-$(date +%Y%m%d-%H%M%S).json"
tmp=/tmp/fault-campaign.lines; : > $tmp
ALOG=/tmp/sp2k-ai_advisor.log   # slm appends each advisor start's sandbox report here
alog0=$(cat $ALOG 2>/dev/null | wc -l)
total=0; failed=0

one() { # <label> <fault_injector fault args...>
  label=$1; shift
  case $label in *"${ONLY:-}"*) ;; *) return 0 ;; esac
  rearm || echo "  (outputs would not re-arm before $label)"
  sleep "${SETTLE_S:-1}"
  line=$("$d"/fault_injector fault "$@" 2>/tmp/fault-campaign.err)
  rc=$?
  if [ -z "$line" ]; then
    line="{\"fault\": \"$label\", \"error\": \"$(tr -d '"\n' < /tmp/fault-campaign.err)\"}"
    failed=$((failed + 1))
  fi
  [ $rc = 0 ] || failed=$((failed + 1))
  echo "$line" >> $tmp
  total=$((total + 1))
  echo "  $label: $line" | cut -c1-200
  sleep 1
}

echo "== fault campaign: $reps of each fault, $servo servo, $(uname -sr)"
i=1
while [ $i -le $reps ]; do
  echo "-- round $i"
  one "jointd crash"   crash  jointd
  one "jointd freeze"  freeze jointd
  one "i2c1 crash"     crash  "$(i2c1_pid)" -w /dev/i2c1 -n i2c-dwc-rpi5
  one "i2c1 freeze"    freeze "$(i2c1_pid)" -w /dev/i2c1 -n i2c-dwc-rpi5
  one "rpi_gpio crash" crash  "$(gpio_pid)" -w /dev/gpio -n rpi_gpio
  one "control_loop kill" kill control_loop
  if hooks_on; then
    one "jointd sensor_implausible" sensor_implausible jointd
  fi
  if [ -n "$(adv_pid)" ]; then
    one "ai_advisor crash"  crash  "$(adv_pid)" -p ai_advisor
    one "ai_advisor freeze" freeze "$(adv_pid)" -p ai_advisor
  fi
  i=$((i + 1))
done
[ -n "${END_SAFE:-}" ] || rearm >/dev/null

{
  printf '{\n  "os": "%s", "kernel": "%s %s", "servo": "%s", "repeats": %s,\n' \
    "$(uname -s)" "$(uname -r)" "$(uname -v)" "$servo" "$reps"
  if [ "$servo" = fake ]; then
    printf '  "note": "fake servo: jointd does not use the I2C bus, so I2C driver faults show the loop is unaffected and the driver restarts, not how the joint recovers",\n'
  fi
  printf '  "faults": [\n'
  sed '$!s/$/,/; s/^/    /' $tmp
  printf '  ],\n  "advisor_log": [\n'   # the advisor's sandbox and start lines during the campaign
  tail -n +$((alog0 + 1)) $ALOG 2>/dev/null | grep -E '^\{"event": "(sandbox|start)"' | sed '$!s/$/,/; s/^/    /'
  printf '  ]\n}\n'
} > "$out"
echo "== $total faults, $failed not measured completely; wrote $out"
