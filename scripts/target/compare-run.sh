#!/bin/sh
# One comparison run, the same script on QNX and on Linux:
#   sh compare-run.sh <idle|load|mem|disk|llm> <seconds> [-i] [-s]
#   sh compare-run.sh soak [hours] [full] [-i]     long unattended run, default 8 h
#                                                  of the memory-only load ("full":
#                                                  memory + SD-card writer)
#
# Starts the stack fresh (fake servo until the joint is wired), arms it, lets it
# settle for 5 s, then measures a window of <seconds>:
#   idle  nothing else running
#   load  fault_injector load: 4 ordinary-priority memory threads plus an
#         SD-card writer (same program, same numbers on both kernels)
#   mem   only the 4 memory threads    disk  only the SD-card writer
#         (to see which half of the load slows the loop)
#   llm   a small language model generating text back to back on cores 0-2
#         (fault_injector llm; llama.cpp and model.gguf in ../llm, see
#         docs/llm.md): a realistic AI load next to the loop
#   soak  hours instead of seconds; the memory-only load by default, because the
#         full load's SD writer measured 1,388 MB per minute (about 660 GB in 8 h) and
#         the memory half causes almost all of the slowdown (results/*-mem-*).
# Before the window, preflight.sh checks the loop's policy, priority, core and
# locked memory (and, in tuned Linux mode, every isolation setting) and the run
# stops if any check fails. Its report goes into the results file.
# Writes results/<label>-<time>.json (ulreport) next to this script.
#
# The label says which kernel and which mode, read from the running system:
#   qnx-<profile>             QNX 8.0, load unpinned (QNX places it anywhere, core 3 included)
#   qnx-isolated-<profile>    QNX 8.0, -i: the load is pinned to cores 0-2, off the loop's
#                             core. Only our load: QNX's own services still float (QNX 8
#                             has no boot-time isolation without a custom boot image).
#   qnx-tuned-<profile>       QNX 8.0 with the quick-start image's display stack out of the
#                             loop's way: drm-rpi5 started on core 0 at boot (on -C 0 in
#                             post_startup.sh), screen, fullscreen-winmgr and io-snd
#                             stopped (slay them first). -i adds -isolated.
#   linux-rt-<profile>        PREEMPT_RT kernel, boot settings as installed
#   linux-rt-tuned-<profile>  PREEMPT_RT + isolcpus=3 irqaffinity=0-2 (rt-tune.sh on)
#                             + performance governor
#   linux-std-<profile>       a non-RT Linux kernel (e.g. stock Raspberry Pi OS)
# -s: simulated GPIO and a 50 ms watchdog timeout (containers/VMs only).
d=$(cd "$(dirname "$0")" && pwd)
usage() { echo "usage: compare-run.sh <idle|load|mem|disk|llm> <seconds> [-i] [-s]  |  compare-run.sh soak [hours] [full] [-i]"; exit 2; }
profile=${1:-}
[ -n "$profile" ] || usage
shift
SOAKLOAD=mem
if [ "$profile" = soak ]; then
  hours=8
  case ${1:-} in [0-9]*) hours=$1; shift ;; esac
  [ "${1:-}" = full ] && { SOAKLOAD=load; shift; }
  secs=$(awk -v h="$hours" 'BEGIN { printf "%d", h * 3600 }')
else
  secs=${1:-}; [ -n "$secs" ] || usage; shift
fi
SIM=""; ISO=0
for a in "$@"; do
  case $a in -s) SIM=-s ;; -i) ISO=1 ;; *) usage ;; esac
done
case $profile in idle|load|mem|disk|llm|soak) ;; *) usage ;; esac
LLM=$(cd "$d/../llm" 2>/dev/null && pwd)
[ "$profile" = llm ] && { [ -n "$LLM" ] && [ -f "$LLM/model.gguf" ] || { echo "compare-run: llm needs ../llm/llama-completion and ../llm/model.gguf"; exit 1; }; }
[ "$profile" = soak ] && [ $SOAKLOAD = load ] && profile=soak-full

if "$d"/loopctl status >/dev/null 2>&1; then
  echo "a stack is already running (on QNX: stop slm's watchdog, loopd, jointd, control_loop first)"; exit 1
fi

# Fairness: QNX 8 runs the Pi 5's cores at a fixed 1500 MHz (no frequency
# scaling). Linux would boost to 2400 MHz, so every Linux run is pinned to the
# same fixed 1500 MHz: performance governor, min = max = 1500000 kHz. Restored
# on exit. Both kernels record temperature, throttle flags and the real ARM
# clock with vcgencmd (the firmware's own tool, present on both) at the start
# and end of the window only: sampling it during the window was measured to
# disturb the loop (QNX idle max 24-29 us -> 50-53 us; it is a firmware mailbox
# call). The throttle word's sticky bits (16-19, "since boot") still reveal any
# throttling or under-voltage that happened in between.
CLOCK_KHZ=1500000
saved=""
save_set() { [ -w "$1" ] || return 0; saved="$saved $1:$(cat "$1")"; echo "$2" > "$1"; }
case $(uname -s) in
QNX)
  # The quick-start image starts a display stack; its driver drm-rpi5 runs
  # threads at priority 140, above the loop (results/wake-trace-qnx-*). Tuned:
  # drm-rpi5 started on core 0 at boot (it also serves vcgencmd's /dev/vcio)
  # and the rest of the display stack stopped. preflight checks both.
  label=qnx
  sh "$d"/preflight.sh --display-running >/dev/null || label=qnx-tuned
  [ $ISO = 1 ] && label=$label-isolated ;;
Linux)
  [ $ISO = 1 ] && { echo "-i is for QNX; on Linux isolation is a boot setting: rt-tune.sh on"; exit 2; }
  if uname -v | grep -q PREEMPT_RT; then label=linux-rt; else label=linux-std; fi
  grep -q "isolcpus=[^ ]*3" /proc/cmdline && label=$label-tuned
  if [ -z "$SIM" ]; then
    for pol in /sys/devices/system/cpu/cpufreq/policy*; do
      [ -d "$pol" ] || continue
      save_set $pol/scaling_governor performance
      # order matters: lower min first, then max, then raise min
      save_set $pol/scaling_min_freq $(cat $pol/cpuinfo_min_freq)
      save_set $pol/scaling_max_freq $CLOCK_KHZ
      echo $CLOCK_KHZ > $pol/scaling_min_freq
      got=$(cat $pol/scaling_cur_freq)
      [ "$got" = "$CLOCK_KHZ" ] || { echo "CPU clock is $got kHz, not $CLOCK_KHZ: refusing to run"; exit 1; }
    done
  fi ;;
*) label=$(uname -s | tr 'A-Z' 'a-z') ;;
esac
label=$label-$profile
mkdir -p "$d/results"
out="$d/results/$label-$(date +%Y%m%d-%H%M%S).json"

thermal() { # one line: "<temp C> <throttled hex> <arm Hz>"
  t=$(vcgencmd measure_temp 2>/dev/null); t=${t#temp=}; t=${t%\'C}
  r=$(vcgencmd get_throttled 2>/dev/null); r=${r#throttled=}
  c=$(vcgencmd measure_clock arm 2>/dev/null); c=${c#*=}
  [ -n "$t" ] && echo "$t $r $c"
}
irq3() { [ -r /proc/interrupts ] && awk 'NR > 1 && $5 ~ /^[0-9]+$/ { s += $5 } END { print s + 0 }' /proc/interrupts; }

for s in /dev/shm /dev/shmem; do rm -f $s/sp2k_samples $s/sp2k_commands $s/sp2k_supervisor $s/sp2k_setpoint 2>/dev/null; done
WDT=""; [ -n "$SIM" ] && WDT="-t 50"
"$d"/watchdog $SIM $WDT > /tmp/cmp-wd.log 2>&1 & WD=$!
sleep 0.3; "$d"/loopd > /tmp/cmp-loopd.log 2>&1 & LD=$!
sleep 0.3; "$d"/jointd -f > /tmp/cmp-jd.log 2>&1 & JD=$!
sleep 0.3; "$d"/control_loop $SIM > /tmp/cmp-loop.log 2>&1 & LOOP=$!
cleanup() {
  kill $LP $LOOP $JD $LD $WD 2>/dev/null; wait 2>/dev/null
  # restore in reverse order (max before min) so every write is accepted
  rev=""; for e in $saved; do rev="$e $rev"; done
  for e in $rev; do echo "${e#*:}" > "${e%%:*}" 2>/dev/null; done
}
# An interrupted run must stop here: without the exit the script would go on
# and write a results file for a cut-short window, its end sample taken after
# cleanup had already restored the clock.
trap cleanup EXIT
trap 'echo "== interrupted: no results file"; exit 1' INT TERM
sleep 1; "$d"/loopctl arm >/dev/null
sleep 5
sh "$d"/preflight.sh $LOOP "$label" $SIM > /tmp/cmp-preflight.txt; pf=$?
sed 's/^/   preflight /' /tmp/cmp-preflight.txt
[ $pf = 0 ] || { echo "== preflight failed: no run"; exit 1; }
LP=""; rm -f /tmp/cmp-thermal.log
VC=""; command -v vcgencmd >/dev/null 2>&1 && [ -z "$SIM" ] && VC=1
[ -n "$VC" ] && thermal > /tmp/cmp-thermal.log && sleep 1
# The kernel's scaling_cur_freq said 1500 MHz while the firmware measured the
# ARM clock at 2400 MHz in one Linux run started 19 s after boot: check the
# firmware's own measurement too, on both kernels, before the window opens.
if [ -s /tmp/cmp-thermal.log ]; then
  mhz=$(awk '{ printf "%d", $3 / 1000000 }' /tmp/cmp-thermal.log)
  [ "$mhz" -ge 1485 ] && [ "$mhz" -le 1515 ] || { echo "== ARM clock measured at $mhz MHz, not 1500: no run"; exit 1; }
fi
I0=$(irq3)
"$d"/ulreport -S /tmp/cmp-base.txt || exit 1

echo "== $label: ${secs} s window starts ($(uname -sr))"
if [ "$profile" != idle ]; then
  AV=""; [ $ISO = 1 ] && AV="-a 3"
  case $profile in
  load|soak-full) KD="" ;;
  soak) KD="-k mem" ;;
  *) KD="-k $profile" ;;
  esac
  if [ "$profile" = llm ]; then
    "$d"/fault_injector llm "$secs" "$LLM" & LP=$!
  else
    "$d"/fault_injector load "$secs" "$d" $AV $KD $SIM & LP=$!
  fi
fi
sleep "$secs"
[ -n "$LP" ] && wait $LP
"$d"/ulreport -S /tmp/cmp-end.txt || exit 1
I1=$(irq3)
[ -n "$VC" ] && thermal >> /tmp/cmp-thermal.log
EXTRA="-P /tmp/cmp-preflight.txt"
[ -s /tmp/cmp-thermal.log ] && EXTRA="$EXTRA -T /tmp/cmp-thermal.log"
[ -n "$I0" ] && [ -n "$I1" ] && EXTRA="$EXTRA -I $((I1 - I0))"
"$d"/ulreport -b /tmp/cmp-base.txt -e /tmp/cmp-end.txt -l "$label" -p "$profile" $EXTRA > "$out" || exit 1
[ "$profile" = llm ] && cp "$LLM/llm-load.log" "${out%.json}.llm.log"
"$d"/ulstat -1
sed -n 's/.*"window": \(.*\),$/   window   \1/p; s/.*"wake_us": \(.*\),$/   wake us  \1/p; s/.*"whole_run": \(.*\),$/   run      \1/p; s/.*"headroom": \(.*\),$/   headroom \1/p; s/.*"thermal": \(.*\),$/   thermal  \1/p' "$out"
grep -q '"valid": false' "$out" && echo "== INVALID RUN: $(sed -n 's/.*"invalid_reason": "\([^"]*\)".*/\1/p' "$out")"
echo "== wrote $out"
