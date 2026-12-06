#!/bin/sh
# One comparison run, the same script on QNX and on Linux:
#   sh compare-run.sh <idle|load> <seconds> [-s]
#
# Starts the stack fresh (fake servo until the joint is wired), arms it, lets it
# settle for 5 s, then measures a window of <seconds>:
#   idle  nothing else running
#   load  fault_injector load: 4 ordinary-priority memory threads, unpinned,
#         plus an SD-card writer (same program, same numbers on both kernels)
# Writes results/<label>-<time>.json (ulreport) next to this script.
#
# The label says which kernel and which mode, read from the running system:
#   qnx-<profile>           QNX 8.0
#   linux-rt-<profile>      PREEMPT_RT kernel, boot settings as installed
#   linux-rt-tuned-<profile> PREEMPT_RT + isolcpus=3 ... (rt-tune.sh on) + performance governor
#   linux-std-<profile>     a non-RT Linux kernel (e.g. stock Raspberry Pi OS)
# -s: simulated GPIO and a 50 ms watchdog timeout (containers/VMs only).
d=$(cd "$(dirname "$0")" && pwd)
profile=${1:?usage: compare-run.sh <idle|load> <seconds> [-s]}
secs=${2:?usage: compare-run.sh <idle|load> <seconds> [-s]}
SIM=${3:-}
case $profile in idle|load) ;; *) echo "profile must be idle or load"; exit 2 ;; esac

if "$d"/loopctl status >/dev/null 2>&1; then
  echo "a stack is already running (on QNX: stop slm's watchdog, loopd, jointd, control_loop first)"; exit 1
fi

govs=""
case $(uname -s) in
QNX) label=qnx ;;
Linux)
  if uname -v | grep -q PREEMPT_RT; then label=linux-rt; else label=linux-std; fi
  if grep -qw "isolcpus=3" /proc/cmdline; then
    label=$label-tuned
    # Tuned mode also pins the CPU clock: save each governor, set performance.
    for g in /sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_governor; do
      [ -w "$g" ] || continue; govs="$govs $g:$(cat "$g")"; echo performance > "$g"
    done
  fi ;;
*) label=$(uname -s | tr 'A-Z' 'a-z') ;;
esac
label=$label-$profile
mkdir -p "$d/results"
out="$d/results/$label-$(date +%Y%m%d-%H%M%S).json"

for s in /dev/shm /dev/shmem; do rm -f $s/sp2k_samples $s/sp2k_commands $s/sp2k_supervisor $s/sp2k_setpoint 2>/dev/null; done
WDT=""; [ -n "$SIM" ] && WDT="-t 50"
"$d"/watchdog $SIM $WDT > /tmp/cmp-wd.log 2>&1 & WD=$!
sleep 0.3; "$d"/loopd > /tmp/cmp-loopd.log 2>&1 & LD=$!
sleep 0.3; "$d"/jointd -f > /tmp/cmp-jd.log 2>&1 & JD=$!
sleep 0.3; "$d"/control_loop $SIM > /tmp/cmp-loop.log 2>&1 & LOOP=$!
cleanup() {
  kill $LP $LOOP $JD $LD $WD 2>/dev/null; wait 2>/dev/null
  for e in $govs; do echo "${e#*:}" > "${e%%:*}"; done
}
trap cleanup EXIT INT TERM
sleep 1; "$d"/loopctl arm >/dev/null
sleep 5
"$d"/ulreport -S /tmp/cmp-base.txt || exit 1

echo "== $label: ${secs} s window starts ($(uname -sr))"
LP=""
if [ "$profile" = load ]; then
  "$d"/fault_injector load "$secs" "$d" $SIM & LP=$!
fi
sleep "$secs"
[ -n "$LP" ] && wait $LP
"$d"/ulreport -b /tmp/cmp-base.txt -l "$label" -p "$profile" > "$out" || exit 1
"$d"/ulstat -1
sed -n 's/.*"window": \(.*\),$/   window   \1/p; s/.*"wake_us": \(.*\),$/   wake us  \1/p; s/.*"whole_run": \(.*\),$/   run      \1/p' "$out"
echo "== wrote $out"
