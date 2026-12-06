#!/bin/sh
# One long comparison run, safe to leave overnight:
#   sh long-run.sh <idle|load|mem|disk> <hours> [-i]      (as root, on the Pi)
# Started detached by scripts/long-run.sh from the Mac. On QNX it stops our SLM
# stack first and starts it again afterwards; compare-run.sh does the rest and
# writes results/<label>-<time>.json as usual. Progress: /tmp/long-run.log.
d=$(cd "$(dirname "$0")" && pwd)
profile=${1:?profile}; hours=${2:?hours}; shift 2
secs=$(awk -v h="$hours" 'BEGIN { printf "%d", h * 3600 }')
CTL=""
if [ "$(uname -s)" = QNX ] && [ -e /dev/sp2k/slm ]; then
  CTL="slmctl -n /dev/sp2k/slm"
  for c in control_loop jointd loopd watchdog; do $CTL "stop $c" >/dev/null 2>&1; done
  sleep 1
fi
echo "long run: $profile for $hours h ($secs s), started $(date)"
sh "$d/compare-run.sh" "$profile" "$secs" "$@"
rc=$?
echo "long run finished $(date), exit $rc"
if [ -n "$CTL" ]; then
  for c in watchdog loopd jointd control_loop; do $CTL "start $c" >/dev/null 2>&1; sleep 0.7; done
  echo "slm stack restarted"
fi
exit $rc
