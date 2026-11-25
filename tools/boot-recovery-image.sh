#!/bin/bash
# Write a boot image to the tablet's recovery partition from whatever is running (the
# spike over its serial shell, LineageOS over adb) and boot it once. The image does not
# have to be the spike: this is how the Android boot image gets there.
# usage: boot-recovery-image.sh IMAGE
set -u
[ -f "$(dirname "$0")/local.env" ] && . "$(dirname "$0")/local.env"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}
export ANDROID_SERIAL=$SER
W=/mnt/aosp/tmp/work
IMG=${1:?usage: boot-recovery-image.sh IMAGE}
RECOVERY_DEV=/dev/block/platform/soc/11230000.mmc/by-name/recovery
say() { echo "$(date +%T) $*"; }
die() { say "STOP: $*"; exit 1; }
sh_spike() { sudo -n python3 -I -u $W/spike-shell.py "$@"; }
gadget() { local d; for d in /dev/ttyACM*; do [ -e "$d" ] || continue; udevadm info -q property -n "$d" 2>/dev/null | grep -qx 'ID_VENDOR_ID=0525' && return 0; done; return 1; }
in_fastboot() { timeout 5 fastboot devices 2>/dev/null | grep -q $SER; }
on_adb() { [ "$(timeout 5 adb get-state 2>/dev/null)" = device ]; }
booted() { [ "$(timeout 5 adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ]; }
wait_for() { local t=$SECONDS; until $2; do [ $((SECONDS-t)) -ge $1 ] && return 1; sleep 2; done; }

if gadget; then
  say "serial shell is up: uploading $(basename $IMG) to recovery"
  sh_spike --wait 5 --timeout 60 --upload $IMG recovery '!cappu-helper restart || echo b > /proc/sysrq-trigger' 2>&1 | grep -E 'upload|sent' | cut -c1-120
elif in_fastboot; then
  say "in fastboot: booting LineageOS to write the image"
  timeout 20 fastboot reboot >/dev/null 2>&1
fi
if ! in_fastboot; then
  if ! gadget; then
    wait_for 300 booted || die "LineageOS did not come up"
    # not straight after boot: a push in the first seconds wedged the tablet's USB once
    UP=$(adb shell cat /proc/uptime 2>/dev/null | cut -d. -f1)
    [ "${UP:-0}" -lt 90 ] && { say "LineageOS up for ${UP:-?} s: waiting until 90 s"; sleep $((90 - ${UP:-0})); }
    # adbd restarts when it switches to root, a few seconds after the command returns:
    # a push started in between fails ("failed to read copy response")
    adb root >/dev/null 2>&1
    is_root() { [ "$(timeout 5 adb shell id -u 2>/dev/null | tr -d '\r')" = 0 ]; }
    sleep 3; wait_for 40 is_root || die "adb did not come back as root"; sleep 2; is_root || wait_for 20 is_root
    SZ=$(stat -c %s $IMG); SUM=$(sha256sum $IMG | cut -d' ' -f1)
    for try in 1 2; do
      adb push $IMG /data/local/tmp/boot.img >/dev/null 2>&1 || { say "adb push failed (try $try)"; sleep 5; continue; }
      adb shell "dd if=/data/local/tmp/boot.img of=$RECOVERY_DEV bs=1048576 2>/dev/null; sync; rm /data/local/tmp/boot.img"
      GOT=$(adb shell "head -c $SZ $RECOVERY_DEV | sha256sum" | cut -d' ' -f1)
      [ "$GOT" = "$SUM" ] && break
      say "recovery does not match after writing (try $try)"; sleep 5
    done
    [ "${GOT:-}" = "$SUM" ] || die "recovery does not match the image after two writes"
    say "written and verified; adb reboot bootloader"
    adb reboot bootloader
  fi
  wait_for 120 in_fastboot || die "tablet did not reach fastboot"
fi
timeout 20 fastboot getvar product >/dev/null 2>&1 || die "fastboot not answering"
timeout 20 fastboot oem reboot-recovery >/dev/null 2>&1
say "booting $(basename $IMG)"
