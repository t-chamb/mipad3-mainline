#!/bin/bash
# Build the 7.4 kernel for the Mi Pad 3 (Image.gz and the modules) from the arm64 defconfig
# and the cappu-*.config fragments. The device tree is compiled by mkspike-bootimg.sh.
# Packs nothing and never flashes.
set -e
# S: kernel source tree, O: build directory (both can be set from the environment, for a
# build of another worktree that leaves the usual build directory alone); made absolute,
# since make runs in the source tree
S=$(realpath "${S:-/mnt/aosp/mainline/src/linux}")
D=/mnt/aosp/mainline/mipad3-dts
O=$(realpath -m "${O:-/mnt/aosp/mainline/build-cappu}")
mkdir -p $O
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
cd $S
make -s O=$O defconfig
# FRAGS: config fragments merged in this order on top of the defconfig
FRAGS=${FRAGS:-"$D/cappu-spike.config $D/cappu-trim.config $D/cappu-android.config $D/cappu-sleep.config $D/cappu-camera.config $D/cappu-sensors.config $D/cappu-vcodec.config"}
scripts/kconfig/merge_config.sh -m -O $O $O/.config $FRAGS >/dev/null
make -s O=$O olddefconfig
# report requested options that did not survive dependency resolution. A later fragment
# overrides an earlier one (merge_config.sh), so only the last request for an option counts.
declare -A want
while IFS= read -r l; do
  case "$l" in
    CONFIG_*=*) want[${l%%=*}]=$l;;
    "# CONFIG_"*" is not set") k=${l#\# }; want[${k%% *}]=$l;;
  esac
done < <(cat $FRAGS)
for l in "${want[@]}"; do
  case "$l" in
    CONFIG_*=*) k=${l%%=*}; v=${l#*=}; grep -qx "$k=$v" $O/.config || echo "NOT APPLIED: $l (got: $(grep -E "^$k=|# $k is not set" $O/.config))";;
    "# CONFIG_"*" is not set") k=${l#\# }; k=${k%% *}; grep -q "^$k=" $O/.config && echo "NOT APPLIED: $l (got: $(grep "^$k=" $O/.config))";;
  esac
done
nice -n 10 make -s O=$O -j16 Image.gz modules 2>&1 | grep -v -E '^\s*$' | tail -20
ls -l $O/arch/arm64/boot/Image $O/arch/arm64/boot/Image.gz
echo BUILD-DONE
