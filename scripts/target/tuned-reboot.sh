#!/bin/sh
# QNX only, as root: reboot once with the display driver drm-rpi5 on core 0, the
# qnx-tuned setup. post_startup.sh (sp2k edit at the drm-rpi5 line) sees the flag,
# deletes it, and starts drm-rpi5 with `on -C 0` in the background; every other
# boot and every power-on starts it on all cores, as the image ships.
# Why one boot at a time: a drm-rpi5 pinned to one core can hang on start-up (one
# of its threads at priority 253 keeps the core; the start-up threads never run).
# Started in the background, a hang costs the display, never the boot or SSH.
# After the reboot: slay screen, fullscreen-winmgr and io-snd, then preflight
# checks drm-rpi5's runmask (0x00000001) before each qnx-tuned window. If
# /dev/vcio is missing, drm-rpi5 hung: run this again.
set -e
[ "$(uname -s)" = QNX ] || { echo "tuned-reboot: QNX only"; exit 1; }
grep -q pin-drm-once /system/etc/startup/post_startup.sh ||
  { echo "tuned-reboot: post_startup.sh has no sp2k drm-rpi5 hook"; exit 1; }
mkdir -p /data/sp2k
: > /data/sp2k/pin-drm-once
sync
echo "tuned-reboot: rebooting; drm-rpi5 on core 0 for this one boot"
shutdown -S reboot
