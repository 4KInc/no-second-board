#!/bin/sh
# Copy the Pi binaries and target scripts to the board.
#   scripts/deploy.sh [user@host]      default qnxuser@qnxpi.local
# QNX's quick-start image asks for hmac-sha2-256 on some clients; harmless elsewhere.
set -eu
host=${1:-qnxuser@qnxpi.local}
repo=$(cd "$(dirname "$0")/.." && pwd)
ssh -o MACs=hmac-sha2-256 "$host" 'mkdir -p ul'
scp -o MACs=hmac-sha2-256 "$repo"/build/aarch64le/* "$repo"/scripts/target/*.sh "$repo"/scripts/target/*.xml "$host":ul/
echo "deployed to $host:ul/  (on the Pi as root: sh ~qnxuser/ul/fake-demo.sh)"
