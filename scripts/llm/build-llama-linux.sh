#!/bin/sh
# Build llama.cpp for the Pi 5 on Linux (arm64), same commit, options and
# patch as the QNX build (the patch only adds QNX branches), in Docker:
#   scripts/llm/build-llama-linux.sh     -> build/llm/linux/bin
set -eu
repo=$(cd "$(dirname "$0")/../.." && pwd)
img=sp2k-llm-linux-build
docker image inspect $img >/dev/null 2>&1 ||
  docker build --platform linux/arm64 -t $img -f "$repo/docker/llm-linux-build.Dockerfile" "$repo/docker"
docker run --rm --platform linux/arm64 -v "$repo:/w" -w /w/build/llm/llama.cpp $img sh -c '
  set -e
  cmake -S . -B /w/build/llm/linux -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
    -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_CPU_ARM_ARCH=armv8.2-a+dotprod+fp16 \
    -DLLAMA_CURL=OFF -DLLAMA_OPENSSL=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_SERVER=OFF -DLLAMA_SUBPROCESS=OFF \
    -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" >/dev/null
  cmake --build /w/build/llm/linux -j8 --target llama-completion llama-bench 2>&1 | grep -E -A3 "error|FAILED" | head -40
  ls -la /w/build/llm/linux/bin'
