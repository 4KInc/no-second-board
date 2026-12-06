# Native arm64 kernel build for the Pi 5 (no cross-compiler needed on Apple silicon).
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      bc bison flex libssl-dev make gcc libc6-dev libncurses-dev kmod cpio rsync python3 \
      xz-utils git ca-certificates perl \
 && rm -rf /var/lib/apt/lists/*
