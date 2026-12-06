#!/bin/sh
# Soak run on the Pi as root: the stack with the fake servo, armed, then CPU
# load at FIFO 55 on cores 0, 1 and 2 (the loop owns core 3). Counters every 30 s.
#   sh soak.sh [minutes-before] [minutes-of-load] [minutes-after]   default 2 5 3
# Under load jointd (FIFO 30, core 1) is starved by the spinner on its core, so
# samples go stale and the outputs latch safe: expected. The number that matters
# is "missed": the loop's own deadlines.
. "$(dirname "$0")/common.sh"
pre=${1:-2}; load=${2:-5}; post=${3:-3}
trap 'kill $SP 2>/dev/null; stack_stop' INT TERM EXIT

every30() { n=$(( $1 * 2 )); while [ "$n" -gt 0 ]; do sleep 30; stat "$2"; n=$(( n - 1 )); done; }

stack_start -f
arm
echo "=== baseline ${pre} min ==="
every30 "$pre" base
echo "=== spin load on cores 0-2 for ${load} min ==="
"$d"/fault_injector spin $(( load * 60 )) & SP=$!
every30 "$load" load
wait $SP 2>/dev/null
echo "=== after load ${post} min (re-armed) ==="
arm
every30 "$post" post
