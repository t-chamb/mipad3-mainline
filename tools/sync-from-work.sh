#!/bin/bash
# Bring this repository up to date from the places the work is done: the scripts of the
# scratch directory into tools/ (with the tablet's serial number taken out: the copies
# read it from ANDROID_SERIAL, which tools/local.env, not tracked, may set), the
# multi-boot tools into tools/multiboot/, the Ubuntu scripts into ubuntu/, the GPU
# measurements into userspace/tests/gpu-bench/, LineageOS 19.1's kernel patches and build
# scripts into lineageos-19.1/, the LineageOS 24 device tree and the changes to other
# projects of the Android tree into android/, the Mesa recipes and series, and the
# Android test programs into userspace/tests/android/. Ends with a check that no file
# git would take holds the serial number.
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
      $W/exit-test.sh $W/soak-monitor.sh $W/preloader-peek.py $W/los-boot-ramoops.py \
      $W/android-boot-lvm.conf $W/android-boot-lvm-linux.conf $W/android-boot-rescue.conf \
      $W/android-boot-lvm-direct.conf $W/android-boot-lvm-loader.conf \
      $W/los24-uibench.sh $W/los24-uibench-summary.py $W/los24-verify.sh \
      $W/los24-soak-start.sh $W/los24-soak-stop.sh $T/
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

# multi-boot: the storage conversion, the static LVM tools' build, and the rehearsal in
# QEMU (sources only: the GPT dumps of the tablet, logs and binaries stay out)
MB=$W/multiboot
mkdir -p $T/multiboot/ondevice $T/multiboot/vm
cp -p $MB/build-tools.sh $MB/build-vmkernel.sh $MB/build-vmkernel-x86.sh $MB/gpt-plan.py \
      $MB/multiboot-convert.py $MB/multiboot-fill.sh $MB/backup-19.1.sh $MB/vendor-manifest.py \
      $MB/volumes.map $T/multiboot/
cp -p $MB/ondevice/lvm.conf $MB/ondevice/lvm-android.conf $MB/ondevice/android-boot-lvm.conf \
      $T/multiboot/ondevice/
cp -p $MB/vm/*.c $MB/vm/*.sh $MB/vm/*.py $MB/vm/*.conf $T/multiboot/vm/

# Ubuntu: the root file system, the Mesa, GStreamer and phoc packages, and the GPU
# measurements behind android/mesa-26.3-cappu/NOTES.txt (sources, scripts and results)
L=$W/linux; UB=$T/../ubuntu; GB=$T/../userspace/tests/gpu-bench
mkdir -p $UB/files $UB/gst-plugins-good/patches $GB
cp -p $L/build-rootfs.sh $L/build-sysroot.sh $L/build-mesa.sh $L/build-deqp.sh \
      $L/build-deqp-gles.sh $L/apply-tuning.sh $L/ubuntu-write-vendor.sh \
      $L/ubuntu-write-volume.sh $L/ubuntu-write-recovery.sh $L/mesa-aarch64-ubuntu.cross $UB/
# the tuning (files/tuning.list names every file) and the rotation hwdb
mkdir -p $UB/files/xdg-phosh-autostart $UB/files/uclamp
cp -p $L/files/61-sensor-local.hwdb $L/files/tuning.list $L/files/*.conf $L/files/*.pref \
      $L/files/*.gschema.override $L/files/xkb-* $UB/files/
cp -p $L/files/xdg-phosh-autostart/*.desktop $UB/files/xdg-phosh-autostart/
cp -p $L/files/uclamp/README $L/files/uclamp/cappu-uclamp.service \
      $L/files/uclamp/user@1000.service.d-cappu-uclamp.conf $UB/files/uclamp/
cp -p $L/gst-good/build-gst-good.sh $UB/gst-plugins-good/
rm -f $UB/gst-plugins-good/patches/*.patch
cp -p $L/gst-good/patches/*.patch $UB/gst-plugins-good/patches/
mkdir -p $UB/phoc/patches
cp -p $L/phoc/build-phoc.sh $UB/phoc/
rm -f $UB/phoc/patches/*.patch
cp -p $L/phoc/patches/*.patch $UB/phoc/patches/
cp -p $L/bench/*.c $L/bench/*.py $L/bench/*.sh $L/bench/fillbench-*.txt \
      $L/bench/EXPERIMENT-opaque-classification.diff $GB/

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
  # frameworks/base: one commit on a local branch
  git -C $R/frameworks/base diff c467c3641187 cappu-screenrecord > $P/frameworks-base-screenrecord-size.diff
  # frameworks/base and Launcher3: fewer offscreen layers, two and one commits on local
  # branches (2026-12-22)
  git -C $R/frameworks/base diff cappu-screenrecord cappu-render > $P/frameworks-base-render.diff
  git -C $R/packages/apps/Launcher3 diff 0f245c5423ac cappu-render > $P/packages-apps-Launcher3-render.diff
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
# (on Mesa 26.3.3 since 2026-12-23: the tag mesa-26.3.3 and the branch cappu-26.3.3)
if git -C $MS rev-parse -q --verify cappu-26.3.3 >/dev/null 2>&1; then
  rm -f $T/../android/mesa-26.3-cappu/0*.patch
  git -C $MS format-patch -q --no-signature --zero-commit \
    mesa-26.3.3..cappu-26.3.3 -o $T/../android/mesa-26.3-cappu
fi
# the kernel itself is published as branches of github.com/t-chamb/linux (README)
# LineageOS 19.1's kernel: the f_fs backports its boot image carries (README of lineageos-19.1/)
K19=${CAPPU_KERNEL19:-/mnt/aosp/lineage-19.1/kernel/xiaomi/cappu}
if git -C $K19 rev-parse -q --verify cappu-19.1-ffs-aio >/dev/null 2>&1; then
  rm -f $T/../lineageos-19.1/kernel/0*.patch
  git -C $K19 format-patch -q --no-signature --zero-commit \
    t-chamb/cappu-lineage-19.1-ddk19..cappu-19.1-ffs-aio -o $T/../lineageos-19.1/kernel
fi
KB=${CAPPU_KBUILD19:-/mnt/aosp/kbuild-gcc}
[ -f $KB/build19.sh ] && cp -p $KB/build19.sh $KB/mkboot19.sh $T/../lineageos-19.1/
# test programs for the Android side
U=${CAPPU_USERSPACE:-/mnt/aosp/mainline/userspace}
[ -d $U/tests/android ] && mkdir -p $T/../userspace/tests/android \
  && cp -p $U/tests/android/*.c $T/../userspace/tests/android/
# the other directories of userspace/tests and docs/ are kept by hand
# nothing that names the tablet may be left in what gets published: every file git would
# take (tracked, or new and not ignored)
if [ -f $T/local.env ]; then
  SERIAL=$(sed -n 's/^ANDROID_SERIAL=//p' $T/local.env)
  [ -n "$SERIAL" ] && HITS=$(cd $T/.. && git ls-files -z -c -o --exclude-standard |
      grep -zv '^tools/local.env$' | xargs -0 grep -l -F -e "$SERIAL" -- || true)
  if [ -n "${HITS:-}" ]; then
    echo "$HITS"; echo "the tablet's serial number is left in the files above" >&2; exit 1
  fi
fi
