#!/bin/sh
# Build llama.cpp for QNX 8.0 aarch64le in the qnx800 Docker image.
#   scripts/llm/build-llama-qnx.sh      -> build/llm/qnx/bin (source: scripts/llm/fetch-llama.sh)
set -eu
repo=$(cd "$(dirname "$0")/../.." && pwd)
docker run --rm --platform linux/amd64 \
  -v "$HOME/qnx800:/home/$USER/qnx800:ro" -v "$HOME/.qnx:/home/$USER/.qnx" \
  -v "$repo:/w" -w /w/build/llm/llama.cpp qnx800:latest bash -c '
  set -e
  source ~/qnx800/qnxsdp-env.sh >/dev/null
  cmake -S . -B /w/build/llm/qnx -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/w/scripts/llm/qnx-aarch64le.cmake \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
    -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_CPU_ARM_ARCH=armv8.2-a+dotprod+fp16 \
    -DLLAMA_CURL=OFF -DLLAMA_OPENSSL=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_SERVER=OFF -DLLAMA_SUBPROCESS=OFF \
    -DCMAKE_CXX_STANDARD_LIBRARIES="-lsocket" -DCMAKE_C_STANDARD_LIBRARIES="-lsocket" -DCMAKE_C_FLAGS="-D_QNX_SOURCE" -DCMAKE_CXX_FLAGS="-D_QNX_SOURCE -DSUBPROCESS_HAVE_CWD=0"
  cmake --build /w/build/llm/qnx -j8 --target llama-completion llama-bench llama ggml 2>&1 | grep -E -A3 "error|FAILED" | head -80
  # llm_explainer: our C sources (same flags as the Makefile) linked with llama.cpp
  L=/w/build/llm/qnx; T=$(mktemp -d); cd /w
  for f in llm_explainer sandbox_probe ul_status ul_shm ul_rt rp1_gpio os_qnx; do
    ntoaarch64-gcc -std=gnu11 -O2 -g -Wall -Wextra -Werror -D_QNX_SOURCE -Iinclude \
      -Ibuild/llm/llama.cpp/include -Ibuild/llm/llama.cpp/ggml/include -c src/$f.c -o $T/$f.o
  done
  ntoaarch64-g++ -o $L/bin/llm_explainer $T/*.o $L/src/libllama.a $L/ggml/src/libggml.a \
    $L/ggml/src/libggml-cpu.a $L/ggml/src/libggml-base.a -lm -lsocket
  ls -la /w/build/llm/qnx/bin 2>/dev/null'
