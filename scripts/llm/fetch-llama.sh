#!/bin/sh
# Fetch the llama.cpp source and the model used by the llm load (docs/llm.md):
#   scripts/llm/fetch-llama.sh      -> build/llm/llama.cpp (patched), build/llm/models/model.gguf
# Pinned: llama.cpp commit and the model file's SHA-256; stops if either differs.
set -eu
repo=$(cd "$(dirname "$0")/../.." && pwd)
COMMIT=e07f2c6cb5a89f7a6439f39656fc24d2ad80455e
MODEL_URL=https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/qwen2.5-0.5b-instruct-q4_k_m.gguf
MODEL_SHA=74a4da8c9fdbcd15bd1f6d01d621410d31c6fc00986f5eb687824e7b93d7a9db
mkdir -p "$repo/build/llm/models"
cd "$repo/build/llm"
if [ ! -d llama.cpp ]; then
  git init -q llama.cpp
  git -C llama.cpp remote add origin https://github.com/ggml-org/llama.cpp.git
  git -C llama.cpp fetch -q --depth 1 origin $COMMIT
  git -C llama.cpp checkout -q FETCH_HEAD
  git -C llama.cpp apply "$repo/scripts/llm/llama-qnx.patch"
fi
[ "$(git -C llama.cpp rev-parse HEAD)" = $COMMIT ] || { echo "fetch-llama: llama.cpp is not at $COMMIT"; exit 1; }
m=models/model.gguf
[ -f $m ] || curl -fSL -o $m "$MODEL_URL"
[ "$(shasum -a 256 $m | cut -d' ' -f1)" = $MODEL_SHA ] || { echo "fetch-llama: $m SHA-256 differs"; exit 1; }
echo "fetch-llama: llama.cpp $COMMIT (patched), model $m ok"
