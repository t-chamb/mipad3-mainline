#!/bin/bash
# Restart the Android on the mainline kernel: clean reboot over adb, after which the
# tablet either comes back by itself (exit switch on "recovery") or stops at fastboot
# and is sent to the recovery image from there; then wait for sys.boot_completed.
# Leaves adbd running as root (asked for over the serial shell, as LineageOS refuses
# "adb root" until a setting is changed).
# usage: android-reboot.sh [SECONDS to wait for boot, default 400]
: "${ANDROID_SERIAL:?set ANDROID_SERIAL to the fastboot serial of the tablet}"
W=/mnt/aosp/tmp/work; N=${ADB_ADDR:-10.77.0.2:5555}; A="adb -s $N"; WAIT=${1:-400}
say() { echo "$(date +%T) $*"; }
in_fastboot() { timeout 5 fastboot devices 2>/dev/null | grep -q "$ANDROID_SERIAL"; }
# the host's address on the link goes with the interface each time the tablet re-enumerates
reconnect() { ping -c 1 -W 1 ${N%:*} >/dev/null 2>&1 || $W/link-up.sh >/dev/null 2>&1; adb disconnect $N >/dev/null 2>&1; timeout 5 adb connect $N >/dev/null 2>&1; }
if ! in_fastboot; then
  timeout 10 $A shell reboot 2>/dev/null || sudo -n python3 -I -u $W/spike-shell.py --wait 5 '!reboot' 2>/dev/null
  # With the exit switch on "recovery" (set once Android is up) the tablet comes back
  # by itself; before that, or with the switch on "fastboot", it stops at fastboot.
  t=$SECONDS; sleep 15
  until in_fastboot; do
    up=$(timeout 5 $A shell 'cut -d. -f1 /proc/uptime' 2>/dev/null | tr -d '\r')
    [ -n "$up" ] && [ "$up" -lt 200 ] && break
    [ $((SECONDS-t)) -gt 150 ] && { say "STOP: neither fastboot nor a new boot within 150 s"; exit 1; }
    reconnect; sleep 3
  done
fi
in_fastboot && timeout 20 fastboot oem reboot-recovery >/dev/null 2>&1
t=$SECONDS
until [ "$(timeout 5 $A shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ]; do
  [ $((SECONDS-t)) -gt $WAIT ] && { say "not booted after $WAIT s"; exit 2; }
  reconnect; sleep 6
done
say "Android up after $((SECONDS-t)) s"
sudo -n python3 -I -u $W/spike-shell.py --wait 10 --timeout 30 'setprop service.adb.root 1; setprop ctl.restart adbd' >/dev/null 2>&1
sleep 5; reconnect; sleep 1
[ "$(timeout 5 $A shell id -u 2>/dev/null | tr -d '\r')" = 0 ] && say "adb is root" || say "adb is not root"
