#!/bin/sh
# From the Mac: capture the wake-up trace on the Pi (scripts/target/wake-trace.sh),
# decode it with the SDP's traceprinter (in the qnx800 image) and summarise it.
#   scripts/wake-trace.sh [user@host] [trace_seconds]   default qnxuser@qnxpi.local 4
# Writes results/wake-trace-qnx-<time>.kev.gz (raw trace), .json (the loop's own
# record of the same stretch) and .md (tools/wake_trace.py summary).
set -eu
host=${1:-qnxuser@qnxpi.local}
secs=${2:-4}
repo=$(cd "$(dirname "$0")/.." && pwd)
stamp=$(date +%Y%m%d-%H%M%S)
tmp=$(mktemp -d)
ssh -o MACs=hmac-sha2-256 "$host" "cd ~/ul && sudo -n sh ./wake-trace.sh $secs"
scp -q -o MACs=hmac-sha2-256 "$host":/tmp/wake.kev "$host":/tmp/wake-loop.json "$tmp/"
docker run --rm --platform linux/amd64 -v "$HOME/qnx800:/home/$USER/qnx800:ro" -v "$HOME/.qnx:/home/$USER/.qnx" \
  -v "$tmp:/t" qnx800:latest bash -c 'source ~/qnx800/qnxsdp-env.sh >/dev/null && traceprinter -f /t/wake.kev > /t/wake.txt'
gzip -9 -c "$tmp/wake.kev" > "$repo/results/wake-trace-qnx-$stamp.kev.gz"
cp "$tmp/wake-loop.json" "$repo/results/wake-trace-qnx-$stamp.json"
{
  echo "# What delays the loop's wake-up (QNX kernel trace, full load)"
  echo
  echo "Raw trace: \`wake-trace-qnx-$stamp.kev.gz\` (decode: \`traceprinter -f\`); the loop's own record of the same stretch: \`wake-trace-qnx-$stamp.json\`. Captured by \`scripts/target/wake-trace.sh\`, summarised by \`tools/wake_trace.py\`."
  echo
  echo '```'
  python3 "$repo/tools/wake_trace.py" "$tmp/wake.txt" 5
  echo '```'
} > "$repo/results/wake-trace-qnx-$stamp.md"
rm -rf "$tmp"
sed -n 1,40p "$repo/results/wake-trace-qnx-$stamp.md"
