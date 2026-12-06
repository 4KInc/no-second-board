#!/bin/sh
# Install ai_advisor where its own user (uid 5210, group sp2k-advise) can run
# it without access to anyone's home directory (as root):
#   sh advisor-install.sh
# QNX: /data/sp2k/advisor   Linux: /opt/sp2k/advisor
#   bin/ai_advisor   root:root 0755   (the advisor cannot change its own program)
#   state/           5210:5202 0700   (its calibration file; nothing else is writable to it)
set -eu
d=$(cd "$(dirname "$0")" && pwd)
case $(uname -s) in QNX) base=/data/sp2k/advisor ;; *) base=/opt/sp2k/advisor ;; esac
mkdir -p "$base/bin" "$base/state"
chown 0:0 "$(dirname "$base")" "$base" "$base/bin"; chmod 0755 "$(dirname "$base")" "$base" "$base/bin"
cp "$d/ai_advisor" "$base/bin/ai_advisor.new" && mv -f "$base/bin/ai_advisor.new" "$base/bin/ai_advisor"
chown 0:0 "$base/bin/ai_advisor"; chmod 0755 "$base/bin/ai_advisor"
chown 5210:5202 "$base/state"; chmod 0700 "$base/state"
ls -ld "$base" "$base/bin" "$base/bin/ai_advisor" "$base/state"
