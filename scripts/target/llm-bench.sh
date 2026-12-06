#!/bin/sh
# Token rate of the llm load's model, with the same threads and pinning as
# `fault_injector llm` (3 threads, each pinned to one of cores 0-2):
#   sh llm-bench.sh          -> results/llm-bench-<os>-<time>.json (llama-bench JSON)
# Prompt processing (64 tokens) and generation (128 tokens), at an empty
# context and at 4096 tokens already in the context, 3 repetitions each.
set -u
d=$(cd "$(dirname "$0")" && pwd)
LLM=$(cd "$d/../llm" && pwd) || exit 1
os=$(uname -s | tr 'A-Z' 'a-z')
out="$d/results/llm-bench-$os-$(date +%Y%m%d-%H%M%S).json"
mkdir -p "$d/results"
case $os in
qnx) PIN="on -C 0" ;;          # QNX 8: one core or all for the process; ggml pins the workers
*)   PIN="taskset -c 0-2" ;;
esac
$PIN "$LLM/llama-bench" -m "$LLM/model.gguf" -t 3 -C 7 --cpu-strict 1 \
  -p 64 -n 128 -d 0,4096 -r 3 -o json > "$out" 2>/tmp/llm-bench.err || { cat /tmp/llm-bench.err; exit 1; }
echo "llm-bench: wrote $out"
