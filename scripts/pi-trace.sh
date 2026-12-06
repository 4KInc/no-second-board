#!/bin/sh
# From the Mac: capture the priority-inheritance trace on the Pi, decode it
# with the SDP's traceprinter (in the qnx800 image) and summarise it.
#   scripts/pi-trace.sh [user@host]       default qnxuser@qnxpi.local
# Writes results/pi-trace-qnx-<time>.kev.gz (raw trace) and .md (summary).
set -eu
host=${1:-qnxuser@qnxpi.local}
repo=$(cd "$(dirname "$0")/.." && pwd)
stamp=$(date +%Y%m%d-%H%M%S)
tmp=$(mktemp -d)
ssh -o MACs=hmac-sha2-256 "$host" 'cd ~/ul && sudo -n sh ./pi-trace.sh'
scp -q -o MACs=hmac-sha2-256 "$host":/tmp/pi.kev "$tmp/pi.kev"
docker run --rm --platform linux/amd64 -v "$HOME/qnx800:/home/$USER/qnx800:ro" -v "$HOME/.qnx:/home/$USER/.qnx" \
  -v "$tmp:/t" qnx800:latest bash -c 'source ~/qnx800/qnxsdp-env.sh >/dev/null && traceprinter -f /t/pi.kev > /t/pi.txt'
gzip -9 -c "$tmp/pi.kev" > "$repo/results/pi-trace-qnx-$stamp.kev.gz"
{
  echo "# Priority inheritance through loopd (QNX kernel trace)"
  echo
  echo "Raw trace: \`pi-trace-qnx-$stamp.kev.gz\` (decode: \`traceprinter -f\`). Captured by \`scripts/target/pi-trace.sh\`."
  echo
  python3 "$repo/tools/pi_trace.py" "$tmp/pi.txt"
} > "$repo/results/pi-trace-qnx-$stamp.md"
rm -rf "$tmp"
cat "$repo/results/pi-trace-qnx-$stamp.md"
