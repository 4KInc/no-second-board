#!/bin/sh
# Linux "tuned" mode for the comparison: give the loop's core 3 to the loop.
# Edits only the RT kernel's own command line (/boot/firmware/rt/cmdline.txt),
# so the stock kernel is untouched. Takes effect on the next boot.
#   sudo sh rt-tune.sh on | off | show
# compare-run.sh sees isolcpus=...3 in /proc/cmdline and labels the run "tuned".
set -eu
f=/boot/firmware/rt/cmdline.txt
# Core 3 is given to the loop alone, the standard real-time Linux recipe:
#   isolcpus=managed_irq,domain,3  scheduler keeps every unpinned task off core 3,
#                                  and managed device interrupts avoid it
#   nohz_full=3                    no scheduler tick on core 3 while it runs one task
#                                  (needs CONFIG_NO_HZ_FULL: built in by build-rt-kernel.sh)
#   rcu_nocbs=3                    RCU callbacks run on cores 0-2 (CONFIG_RCU_NOCB_CPU)
#   irqaffinity=0-2                all other device interrupts start on cores 0-2
# compare-run.sh pins the clock to 1500 MHz for every Linux run, tuned or not,
# and records how many interrupts core 3 still took during the window.
PARAMS="isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2"
[ -f $f ] || { echo "$f not found: run install-rt-kernel.sh first"; exit 1; }
strip() { sed -i -e 's/ isolcpus=[^ ]*//; s/ nohz_full=[^ ]*//; s/ rcu_nocbs=[^ ]*//; s/ irqaffinity=[^ ]*//' $f; }
case "${1:-show}" in
on)   strip; sed -i "1 s/\$/ $PARAMS/" $f; echo "tuned on next boot: $PARAMS" ;;
off)  strip; echo "untuned on next boot" ;;
show) ;;
*)    echo "usage: $0 on|off|show"; exit 2 ;;
esac
echo "rt/cmdline.txt: $(cat $f)"
echo "running now:    $(cat /proc/cmdline)"
