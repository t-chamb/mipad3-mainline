#!/bin/bash
# Copy the working scripts from the scratch directory into this directory, with the
# tablet's serial number taken out: the copies read it from ANDROID_SERIAL, which
# tools/local.env (not tracked) may set.
set -e
W=${CAPPU_WORK:-/mnt/aosp/tmp/work}
T=$(cd "$(dirname "$0")" && pwd)
cp -p $W/cappu-init/cappu-helper.c $W/spike-shell.py $W/mkspike-bootimg.sh $W/build-cappu.sh \
      $W/tools/fastboot-unstick.py $W/los-regs.sh $W/android-host.sh $W/mkandroid-bootimg.sh \
      $W/los24-build.sh $W/android-boot.conf $W/nbd-encrypt.py $W/ncm-replay.py $W/ncm-burst.py \
      $W/killer-test.sh $W/killer-measure.py $W/ncm-pattern.sh $W/phy-poke.sh $W/link-up.sh \
      $W/panel-dump.py $W/panel-x.sh $W/panel-rd-android.sh $W/tps-probe.sh \
      $W/android-reboot.sh $W/android-ui.py $W/android-scroll-bench.sh $W/android-framestats.py \
      $W/android-perf.sh $W/android-gpu-jobs.sh $W/android-swap-lib.sh \
      $W/android-boot-local.conf $W/android-install-local.sh $W/userdata-backup.sh \
      $W/preloader-mode.py $W/android-flash-boot.sh $W/android-ui-stress.sh \
      $W/android-sleepwake-soak.sh $W/android-sleepwake-loop.sh $W/hangwatch.sh \
      $W/gputrace-setup.sh $W/stallcap.sh $W/disp-regs.sh $W/ovl-watch.sh \
      $W/android-try-libs.sh $W/android-coldstart-loop.sh $W/hwr-watch.sh \
      $W/exit-test.sh $W/soak-monitor.sh $W/preloader-peek.py $W/los-boot-ramoops.py $T/
# the configuration the boot image's toybox was built with
cp -p $W/toybox-build/.config $T/toybox.config
for f in spike-loop.sh spike-park.sh pull-crashlog.sh wait-then-loop.sh spike-soak.sh \
         boot-recovery-image.sh boot-variant.sh resume-after-reset.sh; do
  sed -E \
    -e 's|^SER=[A-Z0-9]{16}$|[ -f "$(dirname "$0")/local.env" ] \&\& . "$(dirname "$0")/local.env"\nSER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}|' \
    -e 's|^export ANDROID_SERIAL=[A-Z0-9]{16}$|[ -f "$(dirname "$0")/local.env" ] \&\& . "$(dirname "$0")/local.env"\nexport ANDROID_SERIAL=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}|' \
    $W/$f > $T/$f
  chmod +x $T/$f
done

# the Android device tree, without its binaries: the prebuilt Mesa libraries (built as
# android/mesa-26.3-BUILD-NOTES.txt says) and the VPU firmware (from linux-firmware, see
# firmware/Android.bp); android/source-patches/README lists the six files
R=${CAPPU_ANDROID:-/mnt/aosp/lineage-24.0}
A=$R/device/xiaomi/cappu_ml
[ -d $A ] && rsync -a --delete --exclude 'mesa-prebuilt/lib64/*.so' \
  --exclude 'firmware/mediatek/mt8173/*.bin' --exclude '*.orig' \
  $A/ $T/../android/device-xiaomi-cappu_ml/
# the changes to other projects of the Android tree (android/source-patches/README)
P=$T/../android/source-patches
if [ -d $R/external/minigbm ]; then
  mkdir -p $P
  # working-tree changes against the revision of the manifest
  git -C $R/system/vold diff > $P/system-vold-fsck-timeout.diff
  git -C $R/external/drm_hwcomposer diff > $P/external-drm_hwcomposer.diff
  git -C $R/external/libyaml diff > $P/external-libyaml.diff
  git -C $R/hardware/lineage/interfaces diff > $P/hardware-lineage-interfaces.diff
  git -C $R/frameworks/base diff > $P/frameworks-base-screenrecord-size.diff
  # minigbm: two commits and the working tree
  git -C $R/external/minigbm diff ce79bbee67b3e2ea7abb110e1415e9ceceaa6471 > $P/external-minigbm.diff
  # v4l2_codec2: a series
  rm -rf $P/external-v4l2_codec2
  git -C $R/external/v4l2_codec2 format-patch -q --no-signature --zero-commit \
    6685af1c65467d0b550d7b904418f65059bc3cbb..cappu-2b -o $P/external-v4l2_codec2
  # libcamera is not a project of the tree, and its branch has merges: one diff against
  # upstream, and the list of the commits
  L=7ae183f58d7c2ee8643f002560d3a616e2a77726
  git -C $R/hardware/libcamera diff $L cappu-android-soong > $P/hardware-libcamera.diff
  git -C $R/hardware/libcamera log --reverse --no-merges --format='%h %s' $L..cappu-android-soong \
    > $P/hardware-libcamera.commits
fi
# Mesa for Android: the recipe, the cross file and the one source change
M=${CAPPU_MESA:-/mnt/aosp/mainline/mesa-android}
[ -d $M ] && cp -p $M/BUILD-NOTES.txt $T/../android/mesa-BUILD-NOTES.txt \
  && cp -p $M/android-aarch64.cross $T/../android/mesa-android-aarch64.cross \
  && cp -p $M/pvr-android.patch $T/../android/mesa-pvr-android.patch
M3=${CAPPU_MESA3:-/mnt/aosp/mainline/mesa-android-26.3}
[ -d $M3 ] && cp -p $M3/BUILD-NOTES.txt $T/../android/mesa-26.3-BUILD-NOTES.txt
# the Mesa 26.3 source changes as a series (NOTES.txt beside them is written by hand)
MS=${CAPPU_MESA_SRC:-/mnt/aosp/mainline/mesa-26.3.1}
if git -C $MS rev-parse -q --verify cappu-26.3-wt >/dev/null 2>&1; then
  rm -f $T/../android/mesa-26.3-cappu/0*.patch
  git -C $MS format-patch -q --no-signature --zero-commit \
    fec8830e9c94b1d67f3d8469467d5529fb2978cd..cappu-26.3-wt -o $T/../android/mesa-26.3-cappu
fi
# the kernel's working tree against its branch head, and the panel driver in full
K=${CAPPU_KERNEL:-/mnt/aosp/mainline/src/linux}
[ -d $K/.git ] && git -C $K diff > $T/../patches/linux-uncommitted.diff \
  && cp -p $K/drivers/gpu/drm/panel/panel-novatek-nt35523.c $T/../patches/
# test programs for the Android side
U=${CAPPU_USERSPACE:-/mnt/aosp/mainline/userspace}
[ -d $U/tests/android ] && mkdir -p $T/../userspace/tests/android \
  && cp -p $U/tests/android/*.c $T/../userspace/tests/android/
# the other directories of userspace/tests and docs/ are kept by hand
# nothing that names the tablet may be left in what gets published
if [ -f $T/local.env ]; then
  SERIAL=$(sed -n 's/^ANDROID_SERIAL=//p' $T/local.env)
  if [ -n "$SERIAL" ] && grep -rl --exclude=local.env "$SERIAL" $T $T/../android $T/../patches $T/../userspace $T/../docs $T/../README.md; then
    echo "the tablet's serial number is left in the files above" >&2; exit 1
  fi
fi
