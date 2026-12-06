#!/bin/sh
# Copy llama-completion, llama-bench, llm_explainer and the model to <host>:llm/ (next to ul/),
# where compare-run.sh's llm profile and llm-bench.sh look for them.
#   scripts/llm/deploy-llm.sh [user@host] [qnx|linux]     default qnxuser@qnxpi.local qnx
set -eu
host=${1:-qnxuser@qnxpi.local}; os=${2:-qnx}
repo=$(cd "$(dirname "$0")/../.." && pwd)
bin="$repo/build/llm/$os/bin"
ssh -o MACs=hmac-sha2-256 "$host" 'mkdir -p llm'
scp -q -o MACs=hmac-sha2-256 "$bin/llama-completion" "$bin/llama-bench" "$bin/llm_explainer" \
  "$repo/build/llm/models/model.gguf" "$host":llm/
echo "deployed llama.cpp ($os) and model.gguf to $host:llm/"
