#!/bin/sh
# Create the groups loopd's access table uses (as root), on QNX or Linux:
#   sp2k-op      (gid 5201) may write the raw setpoint; qnxuser / the Linux user is added
#   sp2k-advise  (gid 5202) may write /dev/loop/advise; the advisor runs as uid 5210 in it
#   sp2k-explain (gid 5203) no loopd node accepts it; llm_explainer runs as uid 5220 in it
#   sh advise-groups.sh [operator-user]     default: qnxuser on QNX, $SUDO_USER on Linux
# Restart loopd afterwards (it resolves the groups at start).
set -eu
case $(uname -s) in QNX) opuser=${1:-qnxuser} ;; *) opuser=${1:-${SUDO_USER:-}} ;; esac
add() { # <name> <gid> <members>
  if grep -q "^$1:" /etc/group; then echo "advise-groups: $1 exists: $(grep "^$1:" /etc/group)"; return; fi
  if [ "$(uname -s)" = Linux ]; then
    groupadd -g "$2" "$1"
    [ -n "$3" ] && usermod -aG "$1" "$3"
  else
    echo "$1::$2:$3" >> /etc/group
  fi
  echo "advise-groups: added $(grep "^$1:" /etc/group)"
}
add sp2k-op 5201 "$opuser"
add sp2k-advise 5202 ""
add sp2k-explain 5203 ""
