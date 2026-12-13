#!/bin/sh
# Build the Pi 5 PREEMPT_RT kernel: Raspberry Pi's own kernel tree and their
# bcm2712_defconfig, with the changes a real-time Linux deployment would make:
#   PREEMPT_RT=y            fully preemptible kernel (EXPERT is its prerequisite)
#   NO_HZ_FULL=y            no scheduler tick on an isolated core running one task
#                           (boot with nohz_full=3; without it the kernel behaves
#                           like the stock NO_HZ_IDLE kernel)
#   RCU_NOCB_CPU=y          RCU callbacks moved off isolated cores (rcu_nocbs=3)
#   HZ_1000                 1 ms tick on the cores that still tick (stock: 250)
# Same kernel version as stock Raspberry Pi OS. The core isolation itself is a
# boot setting (rt-tune.sh on), so one kernel serves both linux-rt (as
# installed) and linux-rt-tuned.
#
#   scripts/linux/build-rt-kernel.sh [branch]      default rpi-6.18.y
#   The kernel in the results was built from rpi-6.18.y at c9052a63bb0e133439573d6eb78cfa98c36f19bf (6.18.66).
#
# Source and objects live in the Docker volume sp2k-kernel (fast; survives
# reruns). The result is build/rt-kernel/sp2k-rt-kernel.tar.gz, laid out to be
# untarred over / on the Pi:
#   boot/firmware/rt/   kernel_2712.img, *.dtb, overlays/   (chosen by os_prefix=rt/)
#   lib/modules/<version>/
# plus the .config and the exact commit, for the README's evidence table.
set -eu
branch=${1:-rpi-6.18.y}
repo=$(cd "$(dirname "$0")/../.." && pwd)
img=sp2k-kernel-build
docker image inspect $img >/dev/null 2>&1 ||
  docker build --platform linux/arm64 -t $img -f "$repo/docker/kernel-build.Dockerfile" "$repo/docker"
mkdir -p "$repo/build/rt-kernel"
docker run --rm --platform linux/arm64 -e BRANCH="$branch" -e JOBS="$(docker info --format '{{.NCPU}}')" \
  -v sp2k-kernel:/k -v "$repo/build/rt-kernel:/out" $img sh -eu -c '
cd /k
if [ ! -d linux/.git ]; then
  git clone --depth 1 --branch "$BRANCH" https://github.com/raspberrypi/linux.git linux
fi
cd linux
git fetch --depth 1 origin "$BRANCH" && git checkout -q FETCH_HEAD
commit=$(git rev-parse HEAD)
echo "== raspberrypi/linux $BRANCH at $commit"

make -s bcm2712_defconfig
scripts/config --enable EXPERT \
  --disable PREEMPT_NONE --disable PREEMPT_VOLUNTARY --disable PREEMPT --disable PREEMPT_LAZY \
  --enable PREEMPT_RT \
  --disable NO_HZ_IDLE --enable NO_HZ_FULL --enable RCU_NOCB_CPU \
  --disable HZ_250 --enable HZ_1000 \
  --set-str LOCALVERSION "-v8-16k-rt"
make -s olddefconfig
for want in PREEMPT_RT NO_HZ_FULL RCU_NOCB_CPU HZ_1000; do
  grep -q "^CONFIG_$want=y" .config || { echo "$want did not stick:"; grep -E "PREEMPT|NO_HZ|RCU_NOCB|^CONFIG_HZ" .config; exit 1; }
done
echo "== config:"; grep -E "^CONFIG_(PREEMPT_RT|PREEMPT_LAZY|HZ|HZ_[0-9]+|NO_HZ_IDLE|NO_HZ_FULL|RCU_NOCB_CPU|CONTEXT_TRACKING_USER|HIGH_RES_TIMERS|ARM64_16K_PAGES|LOCALVERSION)=" .config

t0=$(date +%s); make -j"$JOBS" Image modules dtbs; echo "== compile took $(( $(date +%s) - t0 )) s"
ver=$(make -s kernelrelease)
echo "== built $ver"

rm -rf /tmp/stage && mkdir -p /tmp/stage/boot/firmware/rt/overlays
cp arch/arm64/boot/Image /tmp/stage/boot/firmware/rt/kernel_2712.img
cp arch/arm64/boot/dts/broadcom/bcm2712*.dtb /tmp/stage/boot/firmware/rt/
cp arch/arm64/boot/dts/overlays/*.dtb* arch/arm64/boot/dts/overlays/README /tmp/stage/boot/firmware/rt/overlays/
make -s modules_install INSTALL_MOD_PATH=/tmp/stage INSTALL_MOD_STRIP=1
rm -f /tmp/stage/lib/modules/$ver/build /tmp/stage/lib/modules/$ver/source
tar -C /tmp/stage -czf /out/sp2k-rt-kernel.tar.gz boot lib
cp .config /out/config-$ver
printf "branch %s\ncommit %s\nrelease %s\nchange vs bcm2712_defconfig: EXPERT=y, PREEMPT_RT=y, NO_HZ_FULL=y (was NO_HZ_IDLE), RCU_NOCB_CPU=y, HZ_1000 (was 250), LOCALVERSION=-v8-16k-rt\n" \
  "$BRANCH" "$commit" "$ver" > /out/BUILD-INFO
ls -la /out
'
