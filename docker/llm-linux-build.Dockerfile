# llama.cpp for the Linux side (Pi 5, arm64): the same Debian bookworm base as
# linux-build.Dockerfile, plus a C++ compiler and CMake.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends gcc g++ libc6-dev make cmake ninja-build \
 && rm -rf /var/lib/apt/lists/*
