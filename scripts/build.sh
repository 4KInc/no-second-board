#!/bin/sh
# Build the Pi 5 binaries in the qnx800 Docker image (x86_64 under emulation on a Mac).
# Mounts only the SDP, the QNX licence folder (qcc needs it writable) and this repo.
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd)
docker run --rm --platform linux/amd64 \
  -v "$HOME/qnx800:/home/$USER/qnx800:ro" \
  -v "$HOME/.qnx:/home/$USER/.qnx" \
  -v "$repo:/home/$USER/same-pi-two-kernels" \
  -w "/home/$USER/same-pi-two-kernels" \
  qnx800:latest \
  bash -c 'source ~/qnx800/qnxsdp-env.sh >/dev/null && make "$@"' make "$@"
