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
      $W/exit-test.sh $W/soak-monitor.sh $W/preloader-peek.py $T/
for f in spike-loop.sh spike-park.sh pull-crashlog.sh wait-then-loop.sh spike-soak.sh \
         boot-recovery-image.sh boot-variant.sh resume-after-reset.sh; do
  sed -E \
    -e 's|^SER=[A-Z0-9]{16}$|[ -f "$(dirname "$0")/local.env" ] \&\& . "$(dirname "$0")/local.env"\nSER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}|' \
    -e 's|^export ANDROID_SERIAL=[A-Z0-9]{16}$|[ -f "$(dirname "$0")/local.env" ] \&\& . "$(dirname "$0")/local.env"\nexport ANDROID_SERIAL=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}|' \
    $W/$f > $T/$f
  chmod +x $T/$f
done

# the Android device tree, without the prebuilt Mesa libraries (see android/mesa-prebuilt)
A=${CAPPU_ANDROID:-/mnt/aosp/lineage-24.0}/device/xiaomi/cappu_ml
[ -d $A ] && rsync -a --delete --exclude 'mesa-prebuilt/lib64/*.so' $A/ $T/../android/device-xiaomi-cappu_ml/
[ -d $A/../../../external/minigbm ] && git -C $A/../../../external/minigbm diff > $T/../android/minigbm-drop-master.patch
# Mesa for Android: the recipe, the cross file and the one source change
M=${CAPPU_MESA:-/mnt/aosp/mainline/mesa-android}
[ -d $M ] && cp -p $M/BUILD-NOTES.txt $T/../android/mesa-BUILD-NOTES.txt \
  && cp -p $M/android-aarch64.cross $T/../android/mesa-android-aarch64.cross \
  && cp -p $M/pvr-android.patch $T/../android/mesa-pvr-android.patch
M3=${CAPPU_MESA3:-/mnt/aosp/mainline/mesa-android-26.3}
[ -d $M3 ] && cp -p $M3/BUILD-NOTES.txt $T/../android/mesa-26.3-BUILD-NOTES.txt \
  && cp -p $M3/pvr-android.patch $T/../android/mesa-26.3-pvr-android.patch
# the kernel's working tree against its branch head, and the panel driver in full
K=${CAPPU_KERNEL:-/mnt/aosp/mainline/src/linux}
[ -d $K/.git ] && git -C $K diff > $T/../patches/linux-uncommitted.diff \
  && cp -p $K/drivers/gpu/drm/panel/panel-novatek-nt35523.c $T/../patches/
# test programs for the Android side
U=${CAPPU_USERSPACE:-/mnt/aosp/mainline/userspace}
[ -d $U/tests/android ] && mkdir -p $T/../userspace/tests/android \
  && cp -p $U/tests/android/*.c $T/../userspace/tests/android/
# nothing that names the tablet may be left in what gets published
if [ -f $T/local.env ]; then
  SERIAL=$(sed -n 's/^ANDROID_SERIAL=//p' $T/local.env)
  if [ -n "$SERIAL" ] && grep -rl --exclude=local.env "$SERIAL" $T $T/../android $T/../patches $T/../userspace $T/../README.md; then
    echo "the tablet's serial number is left in the files above" >&2; exit 1
  fi
fi
