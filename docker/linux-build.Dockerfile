# Native arm64 build (and functional test) environment for the Linux side.
# Debian bookworm = the same glibc as Raspberry Pi OS (bookworm), so the
# binaries run on the Pi unchanged.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev make linux-libc-dev procps \
 && rm -rf /var/lib/apt/lists/*
