#!/bin/sh
# Build the Linux (Pi 5, aarch64) binaries in an arm64 Debian bookworm container.
# On an Apple-silicon Mac this runs natively, no emulation.
#   scripts/build-linux.sh [make args]     -> build/linux-aarch64/
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd)
img=sp2k-linux-build
docker image inspect $img >/dev/null 2>&1 ||
  docker build --platform linux/arm64 -t $img -f "$repo/docker/linux-build.Dockerfile" "$repo/docker"
docker run --rm --platform linux/arm64 -v "$repo:/src" -w /src $img make OS=linux "$@"
