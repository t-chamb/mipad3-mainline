#!/bin/bash
# Put a boot image into the tablet's recovery slot from the running mainline Android
# (root adb over the USB link), check it, and restart into it. The slot is the only
# thing written.
# usage: android-flash-boot.sh IMAGE
set -u
W=/mnt/aosp/tmp/work; A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; IMG=${1:?usage: android-flash-boot.sh IMAGE}
: "${ANDROID_SERIAL:?set ANDROID_SERIAL to the fastboot serial of the tablet}"
SZ=$(stat -c %s "$IMG"); SUM=$(sha256sum "$IMG" | cut -d' ' -f1)
[ "$(timeout 10 $A shell id -u | tr -d '\r')" = 0 ] || { echo "STOP: no root adb"; exit 1; }
timeout 10 $A shell 'grep -q PARTNAME=recovery /sys/block/mmcblk0/mmcblk0p8/uevent' || { echo "STOP: mmcblk0p8 is not the recovery partition"; exit 1; }
$A push "$IMG" /data/local/tmp/boot.img >/dev/null || { echo "STOP: push failed"; exit 1; }
GOT=$(timeout 120 $A shell "dd if=/data/local/tmp/boot.img of=/dev/block/mmcblk0p8 bs=1048576 2>/dev/null; sync; rm /data/local/tmp/boot.img; head -c $SZ /dev/block/mmcblk0p8 | sha256sum" | cut -d' ' -f1)
[ "$GOT" = "$SUM" ] || { echo "STOP: recovery does not match the image after writing"; exit 1; }
echo "$(date +%T) $(basename "$IMG") written and verified"
$W/android-reboot.sh ${2:-400}
