#!/bin/sh
# Install llm_explainer and its model where its own user (uid 5220, group
# sp2k-explain) can read them without access to anyone's home directory (as root):
#   sh explainer-install.sh       (from ../llm, put there by scripts/llm/deploy-llm.sh)
# QNX: /data/sp2k/explainer   Linux: /opt/sp2k/explainer
#   bin/llm_explainer   root:root 0755
#   model.gguf          root:root 0644   (nothing in the tree is writable to the explainer)
set -eu
d=$(cd "$(dirname "$0")" && pwd)
llm=$(cd "$d/../llm" && pwd)
case $(uname -s) in QNX) base=/data/sp2k/explainer ;; *) base=/opt/sp2k/explainer ;; esac
mkdir -p "$base/bin"
chown 0:0 "$(dirname "$base")" "$base" "$base/bin"; chmod 0755 "$(dirname "$base")" "$base" "$base/bin"
cp "$llm/llm_explainer" "$base/bin/llm_explainer.new" && mv -f "$base/bin/llm_explainer.new" "$base/bin/llm_explainer"
[ -f "$base/model.gguf" ] && cmp -s "$llm/model.gguf" "$base/model.gguf" || cp "$llm/model.gguf" "$base/model.gguf"
chown 0:0 "$base/bin/llm_explainer" "$base/model.gguf"; chmod 0755 "$base/bin/llm_explainer"; chmod 0644 "$base/model.gguf"
ls -ld "$base" "$base/bin" "$base/bin/llm_explainer" "$base/model.gguf"
