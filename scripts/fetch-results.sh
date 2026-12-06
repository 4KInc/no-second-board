#!/bin/sh
# Copy comparison runs from a Pi into results/ (committed: they are the evidence).
#   scripts/fetch-results.sh [user@host]     default qnxuser@qnxpi.local
set -eu
host=${1:-qnxuser@qnxpi.local}
repo=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$repo/results"
scp -q -o MACs=hmac-sha2-256 "$host:ul/results/*.json" "$repo/results/"
ls -1 "$repo/results"
