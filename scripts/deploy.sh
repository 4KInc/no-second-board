#!/bin/sh
# Copy the Pi binaries and target scripts to the board.
#   scripts/deploy.sh [user@host]      default qnxuser@qnxpi.local
# QNX's quick-start image asks for hmac-sha2-256 on some clients; harmless elsewhere.
#
# Files go to a staging folder first and are then renamed over the old ones:
# QNX refuses to overwrite a program that is running (e.g. one slm supervises),
# but a rename replaces it, and the running copy keeps going until it restarts.
set -eu
host=${1:-qnxuser@qnxpi.local}
repo=$(cd "$(dirname "$0")/.." && pwd)
ssh -o MACs=hmac-sha2-256 "$host" 'mkdir -p ul/.incoming && rm -f ul/.incoming/*'
scp -q -o MACs=hmac-sha2-256 "$repo"/build/aarch64le/* "$repo"/scripts/target/*.sh "$repo"/scripts/target/*.xml \
  "$host":ul/.incoming/
ssh -o MACs=hmac-sha2-256 "$host" 'for f in ul/.incoming/*; do mv -f "$f" ul/ || exit 1; done'
ssh -o MACs=hmac-sha2-256 "$host" 'mkdir -p ul/explainer'
scp -q -o MACs=hmac-sha2-256 "$repo"/tests/explainer/*.txt "$host":ul/explainer/
echo "deployed to $host:ul/  (on the Pi as root: sh ~qnxuser/ul/fake-demo.sh)"
