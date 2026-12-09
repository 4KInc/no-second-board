#!/bin/sh
# Preflight for one comparison run: checks, from the OS's own view, that the
# run is configured the way the results will claim. Called by compare-run.sh
# once the stack is up; prints one line per check and exits 1 if any FAILs, so
# a misconfigured run never produces a results file.
#   sh preflight.sh <control_loop pid> <label> [-s]
# Line format: "ok <check>: <detail>", "FAIL <check>: <detail>", "info <check>: <detail>".
#
# Every run:      the loop thread's policy (SCHED_FIFO), priority (above 63,
#                 out of reach of non-root processes; see include/ul_rt.h), CPU
#                 affinity (core 3) and locked memory, as the kernel reports them.
# linux-*-tuned:  the boot line has isolcpus (with 3), nohz_full=3, rcu_nocbs=3,
#                 irqaffinity=0-2; the kernel reports core 3 isolated and
#                 tickless; every interrupt that can be moved is off core 3
#                 (any still on it is moved here, and the move is checked).
#                 Interrupts whose affinity write is refused (per-CPU ones
#                 such as the local timer) are listed as info: they exist on
#                 every core and cannot be moved.
# QNX display stack started by the quick-start image (not needed by a controller).
# drm-rpi5 is not in the list: it also provides /dev/vcio, which vcgencmd needs,
# so in tuned mode it stays, confined to core 0 from boot.
DISPLAY_STACK="screen fullscreen-winmgr io-snd"
display_running() {   # prints the ones running; exit 0 if any
  r=$(pidin arg 2>/dev/null | awk 'NR > 1 { n = $2; sub(".*/", "", n); print n }' | sort -u)
  hit=""; for p in $DISPLAY_STACK; do echo "$r" | grep -qx "$p" && hit="$hit $p"; done
  [ -n "$hit" ] && echo "$hit"; [ -n "$hit" ]
}
#   sh preflight.sh --display-running   exit 0 if any of DISPLAY_STACK runs
[ "${1:-}" = --display-running ] && { display_running; exit $?; }
pid=${1:?pid}; label=${2:?label}; SIM=${3:-}
fails=0
ok()   { echo "ok $1: $2"; }
fail() { echo "FAIL $1: $2"; fails=$((fails + 1)); }
info() { echo "info $1: $2"; }
# does a CPU list like "0-2,3" include core 3?
has3() { echo "$1" | tr ',' '\n' | awk -F- '{ lo = $1; hi = ($2 == "") ? $1 : $2; if (lo <= 3 && 3 <= hi) f = 1 } END { exit !f }'; }

case $(uname -s) in
Linux)
  st=$(cat /proc/$pid/stat 2>/dev/null) || { fail loop "pid $pid not running"; exit 1; }
  # fields after the ")" of comm: policy is field 41, rt_priority 40 (man 5 proc)
  pol=$(echo "$st" | sed 's/.*) //' | awk '{ print $39 }')
  prio=$(echo "$st" | sed 's/.*) //' | awk '{ print $38 }')
  [ "$pol" = 1 ] && [ "$prio" -gt 63 ] && ok loop-policy "SCHED_FIFO priority $prio" || fail loop-policy "policy $pol (1 = SCHED_FIFO), priority $prio (want > 63)"
  aff=$(awk '/^Cpus_allowed_list/ { print $2 }' /proc/$pid/status)
  [ "$aff" = 3 ] && ok loop-affinity "core $aff" || fail loop-affinity "cores $aff, expected 3"
  lck=$(awk '/^VmLck/ { print $2 }' /proc/$pid/status)
  [ "${lck:-0}" -gt 0 ] && ok loop-mlock "VmLck $lck kB" || fail loop-mlock "VmLck ${lck:-0} kB (mlockall not in effect)"
  # (kernel version and boot line are recorded by ulreport, with identifiers redacted)
  case $label in
  *-tuned-*)
    cl=" $(cat /proc/cmdline) "
    for want in nohz_full=3 rcu_nocbs=3 irqaffinity=0-2; do
      case $cl in *" $want "*) ok cmdline "$want" ;; *) fail cmdline "$want missing" ;; esac
    done
    iso=$(echo "$cl" | tr ' ' '\n' | sed -n 's/^isolcpus=//p')
    [ -n "$iso" ] && has3 "${iso##*,}" && ok cmdline "isolcpus=$iso" || fail cmdline "isolcpus with core 3 missing (got '$iso')"
    v=$(cat /sys/devices/system/cpu/isolated 2>/dev/null)
    [ -n "$v" ] && has3 "$v" && ok kernel-isolated "$v" || fail kernel-isolated "/sys/devices/system/cpu/isolated = '$v'"
    v=$(cat /sys/devices/system/cpu/nohz_full 2>/dev/null)
    [ "$v" = 3 ] && ok kernel-nohz_full "$v" || fail kernel-nohz_full "/sys/devices/system/cpu/nohz_full = '$v'"
    moved=0; kept=""; unmovable=""
    for f in /proc/irq/[0-9]*/smp_affinity_list; do
      n=${f#/proc/irq/}; n=${n%%/*}
      a=$(cat "$f" 2>/dev/null) || continue
      has3 "$a" || continue
      if { echo 0-2 > "$f"; } 2>/dev/null; then
        a=$(cat "$f")
        if has3 "$a"; then kept="$kept $n($a)"; else moved=$((moved + 1)); fi
      else
        unmovable="$unmovable $n"
      fi
    done
    [ -z "$kept" ] && ok irq-affinity "every movable IRQ off core 3 ($moved moved now)" || fail irq-affinity "accepted the move but still on core 3:$kept"
    [ -n "$unmovable" ] && info irq-unmovable "write refused, left as is: IRQ$unmovable"
    eff=""
    for f in /proc/irq/[0-9]*/effective_affinity_list; do
      a=$(cat "$f" 2>/dev/null) || continue
      [ "$a" = 3 ] && { n=${f#/proc/irq/}; eff="$eff ${n%%/*}"; }
    done
    [ -n "$eff" ] && info irq-effective "IRQs whose effective target is core 3:$eff" ;;
  esac ;;
QNX)
  # pidin's prio column: number + policy letter (f = FIFO, r = round robin, o = other, s = sporadic)
  pr=$(pidin -p $pid -F "%a %b %p" 2>/dev/null | awk 'NR > 1 { print $3; exit }')
  case $pr in
    *f) if [ "${pr%f}" -gt 63 ]; then ok loop-policy "SCHED_FIFO priority ${pr%f}"
        else fail loop-policy "SCHED_FIFO priority ${pr%f}: within reach of non-root processes (<= 63)"; fi ;;
    *) fail loop-policy "pidin prio '$pr' (want ...f)" ;;
  esac
  rm=$(pidin -p $pid -F "%i" 2>/dev/null | awk '/Runmask/ { print $3; exit }')
  [ "$rm" = 0x00000008 ] && ok loop-affinity "runmask $rm (core 3)" || fail loop-affinity "runmask '$rm', expected 0x00000008"
  info loop-mlock "mlockall returned success in control_loop (QNX has no per-process locked-memory counter we can read)"
  drm=$(pidin arg 2>/dev/null | awk '$2 ~ /(^|\/)drm-rpi5$/ { print $1; exit }')
  drm_rm=""; [ -n "$drm" ] && drm_rm=$(pidin -p $drm -F "%i" 2>/dev/null | awk '/Runmask/ { print $3; exit }')
  run=$(display_running)
  case $label in
  qnx-tuned*)
    [ -z "$run" ] && ok display-stack "none of $DISPLAY_STACK running" || fail display-stack "running:$run"
    [ "$drm_rm" = 0x00000001 ] && ok drm-rpi5 "pid $drm, runmask $drm_rm (core 0)" || fail drm-rpi5 "pid '$drm', runmask '$drm_rm', expected 0x00000001" ;;
  *)
    info display-stack "running:${run:- none}"
    info drm-rpi5 "pid ${drm:-none}, runmask ${drm_rm:-?} (has threads at priority 140)" ;;
  esac ;;
esac
fw=$(vcgencmd version 2>/dev/null | head -1 | sed 's/ *$//')
info firmware "bootloader/firmware ${fw:-unknown} (vcgencmd version)"
[ -n "$SIM" ] && info sim "simulated GPIO: timing not meaningful"
[ $fails = 0 ]
