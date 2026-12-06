#!/bin/sh
# Copy the Pi binaries and target scripts to the board.
#   scripts/deploy.sh [user@host]      default qnxuser@qnxpi.local
# QNX's quick-start image asks for hmac-sha2-256 on some clients; harmless elsewhere.
set -eu
host=${1:-qnxuser@qnxpi.local}
repo=$(cd "$(dirname "$0")/.." && pwd)
ssh -o MACs=hmac-sha2-256 "$host" 'mkdir -p ul'
scp -o MACs=hmac-sha2-256 "$repo"/build/aarch64le/* "$repo"/scripts/target/*.sh "$host":ul/
echo "deployed to $host:ul/  (run as root on the Pi: su, then sh ~qnxuser/ul/ul-fake.sh)"
