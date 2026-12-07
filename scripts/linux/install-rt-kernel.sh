#!/bin/sh
# Install the PREEMPT_RT kernel next to the stock one on Raspberry Pi OS (Pi 5).
# Run on the Pi, as root, from the folder holding sp2k-rt-kernel.tar.gz:
#
#   sudo sh install-rt-kernel.sh            install, and arm a ONE-SHOT test boot
#   sudo systemctl reboot --reboot-argument="0 tryboot"   boots the RT kernel once
#     (plain `reboot "0 tryboot"` drops the argument on trixie: tryboot stays 0)
#   uname -v                                must say PREEMPT_RT
#   sudo sh install-rt-kernel.sh --permanent   make RT the default (after the test)
#   sudo sh install-rt-kernel.sh --stock       back to the stock kernel
#
# Nothing stock is overwritten. The RT kernel, its .dtb files, overlays and its
# own cmdline.txt live in /boot/firmware/rt/, and the firmware uses them only
# when config.txt (or tryboot.txt) says os_prefix=rt/. If those files are
# missing the firmware ignores the prefix and boots stock. A tryboot boot is
# one-shot: the next reboot is stock again, so a hang costs one power cycle.
set -eu
fw=/boot/firmware
tarball=$(dirname "$0")/sp2k-rt-kernel.tar.gz
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
[ -f $fw/config.txt ] || { echo "$fw/config.txt not found: is this Raspberry Pi OS?"; exit 1; }
grep -q "Raspberry Pi 5" /proc/device-tree/model 2>/dev/null || { echo "not a Raspberry Pi 5"; exit 1; }

strip_prefix() { sed -i '/^os_prefix=rt\//d; /^# sp2k: RT kernel/d' "$1"; }

case "${1:-}" in
--permanent)
  strip_prefix $fw/config.txt
  printf '\n# sp2k: RT kernel (remove these two lines for stock)\n[all]\nos_prefix=rt/\n' >> $fw/config.txt
  echo "config.txt now boots the RT kernel. Undo: sudo sh $0 --stock"; exit 0 ;;
--stock)
  strip_prefix $fw/config.txt
  echo "config.txt boots the stock kernel again (rt/ left in place)"; exit 0 ;;
"") ;;
*) echo "usage: $0 [--permanent|--stock]"; exit 2 ;;
esac

[ -f "$tarball" ] || { echo "$tarball not found"; exit 1; }
ver=$(tar -tzf "$tarball" | sed -n 's#^lib/modules/\([^/]*\)/.*#\1#p' | head -1)
[ -n "$ver" ] || { echo "no lib/modules/<version> in $tarball"; exit 1; }
echo "installing $ver"
# Never unpack into / directly: the archive holds a lib/ directory, and on
# merged-/usr systems (Debian trixie) /lib is a symlink to usr/lib that tar
# would replace with a real directory, leaving no dynamic loader and a system
# that can no longer start any program. Unpack aside, then copy the two parts.
tmp=$(mktemp -d /var/tmp/sp2k-rt.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
tar -xzf "$tarball" -C "$tmp" --no-same-owner
[ -f "$tmp/boot/firmware/rt/kernel_2712.img" ] && [ -d "$tmp/lib/modules/$ver" ] || { echo "unexpected archive layout"; exit 1; }
mkdir -p $fw/rt /usr/lib/modules
cp -a "$tmp/boot/firmware/rt/." $fw/rt/
rm -rf "/usr/lib/modules/$ver"
cp -a "$tmp/lib/modules/$ver" /usr/lib/modules/
depmod -a "$ver"
# Same kernel command line as stock, in the place os_prefix reads it from.
cp $fw/cmdline.txt $fw/rt/cmdline.txt
# One-shot test config: the normal config plus the prefix.
cp $fw/config.txt $fw/tryboot.txt
strip_prefix $fw/tryboot.txt
printf '\n# sp2k: RT kernel (one-shot tryboot)\n[all]\nos_prefix=rt/\n' >> $fw/tryboot.txt
ls $fw/rt/kernel_2712.img $fw/rt/bcm2712-rpi-5-b.dtb $fw/rt/overlays/README >/dev/null
echo "installed. Test it once with:  sudo systemctl reboot --reboot-argument=\"0 tryboot\"   then: uname -v   (expect PREEMPT_RT)"
