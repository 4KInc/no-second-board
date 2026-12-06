#!/bin/sh
# Start a long comparison run on the Pi, detached, so the Mac can disconnect:
#   scripts/long-run.sh <user@host> <compare-run.sh arguments>
#   e.g. scripts/long-run.sh qnxuser@qnxpi.local soak 8        (memory-only load)
#        scripts/long-run.sh qnxuser@qnxpi.local soak 8 full   (memory + SD card)
# Check on it:   ssh <host> tail /tmp/long-run.log
# Fetch result:  scripts/fetch-results.sh <host>
set -eu
host=${1:?user@host}; shift
ssh -o BatchMode=yes -o MACs=hmac-sha2-256 -o LogLevel=ERROR "$host" \
  "cd ~/ul && sudo -n sh -c 'nohup sh ./long-run.sh $* < /dev/null > /tmp/long-run.log 2>&1 &' && sleep 2 && cat /tmp/long-run.log"
