#!/bin/sh
# The fault campaign recorded from outside the OS (run on the Mac).
#   scripts/e2-capture.sh [rounds] [seconds] [user@host] [fake|real]
#   default 10 rounds, 400 s, qnxuser@qnxpi.local, fake servo
# Needs sigrok-cli (brew install sigrok-cli) and a Saleae-compatible fx2lafw
# analyzer wired as in docs/wiring.md: D0 (CH1) timing pin, D1 (CH2) fault
# marker, D2 (CH3) OE, D3 (CH4) servo PWM, GND to header pin 9. The Pi must be
# running our slm (slm-start.sh [--real]). Records D0-D3 at 2 MHz for the whole campaign, fetches the
# campaign's results file, and keeps both in results/ (the capture gzipped):
#   results/faults-<os>-<servo>-<time>.json, results/e2-<os>-<servo>-<time>.vcd.gz
# Then: python3 tools/e2.py <capture> <campaign file>
# ONLY=<label part> (as in fault-campaign.sh) is passed on: e.g.
#   ONLY=sensor_implausible scripts/e2-capture.sh 10 90 qnxuser@qnxpi.local real
set -eu
rounds=${1:-10}; secs=${2:-400}; host=${3:-qnxuser@qnxpi.local}; servo=${4:-fake}
repo=$(cd "$(dirname "$0")/.." && pwd)
SSH="ssh -o BatchMode=yes -o MACs=hmac-sha2-256 -o LogLevel=ERROR"
tmp=$(mktemp -d)
sigrok-cli --scan 2>/dev/null | grep -q fx2lafw || { echo "e2-capture: no fx2lafw analyzer found"; exit 1; }
sigrok-cli -d fx2lafw --config samplerate=2m --time "${secs}s" -C D0,D1,D2,D3 -O vcd -o "$tmp/cap.vcd" &
cap=$!
sleep 3
out=$($SSH "$host" "cd ul && sudo -n env ONLY='${ONLY:-}' sh fault-campaign.sh $rounds $servo" | tee /dev/stderr | sed -n 's/.*wrote .*\/\(faults-[^ ]*\.json\).*/\1/p')
[ -n "$out" ] || { echo "e2-capture: the campaign did not report its results file"; kill $cap; exit 1; }
echo "e2-capture: campaign done; waiting for the ${secs} s capture to end"
wait $cap
scp -q -o MACs=hmac-sha2-256 "$host:ul/results/$out" "$repo/results/"
stamp=${out#faults-}
gzip -9 -c "$tmp/cap.vcd" > "$repo/results/e2-${stamp%.json}.vcd.gz"
rm -rf "$tmp"
python3 "$repo/tools/e2.py" "$repo/results/e2-${stamp%.json}.vcd.gz" "$repo/results/$out"
