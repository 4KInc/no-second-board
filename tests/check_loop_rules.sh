#!/bin/sh
# The code between LOOP-BEGIN and LOOP-END in control_loop.c must not allocate,
# print, sleep, block on a message, or take a lock. Fails the build if it does.
set -eu
f="$(dirname "$0")/../src/control_loop.c"
body=$(awk '/^[[:space:]]*\/\* LOOP-BEGIN \*\/$/{on=1} on{print} /^[[:space:]]*\/\* LOOP-END \*\/$/{on=0}' "$f")
[ -n "$body" ] || { echo "check_loop_rules: LOOP markers not found"; exit 1; }
bad=$(printf '%s\n' "$body" | grep -nE '\b(malloc|calloc|realloc|free|printf|fprintf|puts|perror|fflush|sleep|usleep|nanosleep|delay|MsgSend|MsgSendv|MsgSendnc|pthread_mutex_lock|pthread_cond_wait|open|read|write|name_open|os_link_open|os_chan_recv|clock_nanosleep)\s*\(' \
      | grep -v 'MsgSendPulse' || true)
if [ -n "$bad" ]; then
  echo "check_loop_rules: forbidden call inside the control loop:"
  printf '%s\n' "$bad"
  exit 1
fi
echo "check_loop_rules: control loop body is clean"
