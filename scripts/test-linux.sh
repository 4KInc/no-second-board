#!/bin/sh
# Build the Linux binaries and run the stack smoke test in an arm64 Linux
# container (simulated GPIO). This checks behaviour, not timing: the container
# runs on Docker Desktop's VM kernel, not PREEMPT_RT on the Pi.
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd)
"$repo/scripts/build-linux.sh" >/dev/null
mkdir -p "$repo/build/linux-aarch64"
cp "$repo/scripts/target/stack-smoke.sh" "$repo/build/linux-aarch64/"
docker run --rm --platform linux/arm64 --cpus 4 --cpuset-cpus 0-3 \
  --cap-add SYS_NICE --cap-add IPC_LOCK --ulimit rtprio=99 --ulimit memlock=-1 \
  -v "$repo/build/linux-aarch64:/ul" sp2k-linux-build sh /ul/stack-smoke.sh -s
