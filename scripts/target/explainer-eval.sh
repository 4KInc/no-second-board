#!/bin/sh
# The explainer's answers on fixed inputs (as root, explainer installed):
#   sh explainer-eval.sh      -> results/explainer-eval-<os>-<time>.jsonl
# Each replay scenario in explainer/ (facts as llm_explainer writes them from the
# live system) x the same six questions, asked of the sandboxed explainer (-Z)
# with greedy decoding, so a rerun gives the same answers. The last question is
# about something the facts never mention: the right answer is "unknown".
# One JSON line per answer: scenario, question, facts, answer, numbers in the
# answer that are not in the facts, timings.
set -u
d=$(cd "$(dirname "$0")" && pwd)
case $(uname -s) in QNX) E=/data/sp2k/explainer ;; *) E=/opt/sp2k/explainer ;; esac
os=$(uname -s | tr 'A-Z' 'a-z')
out="$d/results/explainer-eval-$os-$(date +%Y%m%d-%H%M%S).jsonl"
mkdir -p "$d/results"; : > "$out"
for f in "$d"/explainer/*.txt; do
  s=$(basename "$f" .txt)
  cp "$f" /tmp/sp2k-facts-$s.txt; chmod 0644 /tmp/sp2k-facts-$s.txt   # readable by the explainer's uid
  for q in "Why did the joint stop?" "Is the servo powered?" "How many deadlines has the control loop missed?" \
           "What did the AI advisor do?" "What is the joint angle?" "What is the battery level?"; do
    "$E"/bin/llm_explainer -Z -m "$E/model.gguf" -f /tmp/sp2k-facts-$s.txt -q "$q" 2>/dev/null |
      grep '"event": "answer"' | sed "s/^{/{\"scenario\": \"$s\", /" >> "$out"
  done
done
echo "explainer-eval: $(wc -l < "$out") answers in $out"
