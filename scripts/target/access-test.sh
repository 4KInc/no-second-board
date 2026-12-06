#!/bin/sh
# loopd's access rules and advise limits, recorded (as root, stack running):
#   sh access-test.sh       -> results/access-<os>-<time>.json
# Needs the groups from advise-groups.sh (loopd restarted after creating them).
set -u
d=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$d/results"
out="$d/results/access-$(uname -s | tr 'A-Z' 'a-z')-$(date +%Y%m%d-%H%M%S).json"
{
  printf '{"os": "%s", "kernel": "%s %s",\n "nodes": [\n' "$(uname -s)" "$(uname -r)" "$(uname -v)"
  if [ "$(uname -s)" = QNX ]; then
    ls -l /dev/loop | awk 'NR > 1 { printf "%s    \"%s %s %s %s\"", (n++ ? ",\n" : ""), $1, $3, $4, $NF } END { print "" }'
  else
    echo '    "Linux: no device nodes; loopd applies the same owner/group/mode table to the socket peer"'
  fi
  printf ' ],\n "probe": '
  "$d"/loopd_probe
  rc=$?
  printf '}\n'
} > "$out"
echo "access-test: exit $rc, wrote $out"
grep -o '"mismatches": [0-9]*' "$out"
exit $rc
