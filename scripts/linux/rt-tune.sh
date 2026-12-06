#!/bin/sh
# Linux "tuned" mode for the comparison: give the loop's core 3 to the loop.
# Edits only the RT kernel's own command line (/boot/firmware/rt/cmdline.txt),
# so the stock kernel is untouched. Takes effect on the next boot.
#   sudo sh rt-tune.sh on | off | show
# compare-run.sh sees isolcpus=3 in /proc/cmdline, labels the run "tuned" and
# sets the performance governor for the run.
set -eu
f=/boot/firmware/rt/cmdline.txt
# isolcpus: the scheduler keeps everything except explicitly pinned threads off core 3.
# irqaffinity: device interrupts go to cores 0-2. (nohz_full and rcu_nocbs would
# need NO_HZ_FULL / RCU_NOCB_CPU, which the stock config does not enable; the
# RT kernel keeps that config except for PREEMPT_RT, so they are left out.)
PARAMS="isolcpus=3 irqaffinity=0-2"
[ -f $f ] || { echo "$f not found: run install-rt-kernel.sh first"; exit 1; }
strip() { sed -i -e 's/ isolcpus=3//; s/ nohz_full=3//; s/ rcu_nocbs=3//; s/ irqaffinity=0-2//; s/ rcu_nocb_poll//' $f; }
case "${1:-show}" in
on)   strip; sed -i "1 s/\$/ $PARAMS/" $f; echo "tuned on next boot: $PARAMS" ;;
off)  strip; echo "untuned on next boot" ;;
show) ;;
*)    echo "usage: $0 on|off|show"; exit 2 ;;
esac
echo "rt/cmdline.txt: $(cat $f)"
echo "running now:    $(cat /proc/cmdline)"
