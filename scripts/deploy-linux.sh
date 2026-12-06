#!/bin/sh
# Copy the Linux binaries and target scripts to the Pi running Raspberry Pi OS
# (PREEMPT_RT kernel). Same staging-and-rename as deploy.sh, so programs that
# are running get replaced cleanly.
#   scripts/deploy-linux.sh user@host        e.g. pi@sp2k-linux.local
set -eu
host=${1:?usage: scripts/deploy-linux.sh user@host}
repo=$(cd "$(dirname "$0")/.." && pwd)
ssh "$host" 'mkdir -p ul/.incoming && rm -f ul/.incoming/*'
scp -q "$repo"/build/linux-aarch64/* "$repo"/scripts/target/*.sh "$host":ul/.incoming/
ssh "$host" 'for f in ul/.incoming/*; do mv -f "$f" ul/ || exit 1; done'
echo "deployed to $host:ul/  (on the Pi: sudo sh ~/ul/stack-smoke.sh)"
