#!/bin/bash
# Try a rebuilt vendor library on the running Android without rebuilding the vendor
# image: stop the framework, bind-mount the new file over the installed one, start the
# framework again and wait for the UI. Gone at the next reboot.
# usage: android-swap-lib.sh LOCAL_FILE /vendor/PATH
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; F=${1:?local file}; T=${2:?path under /vendor}
N=/data/local/tmp/$(basename $T)
$A shell "stop; sleep 2; umount $T 2>/dev/null; true"
$A push "$F" $N >/dev/null 2>&1 || { echo "push failed"; exit 1; }
$A shell "chmod 644 $N; mount -o bind $N $T && md5sum $T | cut -c1-12; logcat -c; start"
t=$SECONDS
until $A shell 'dumpsys window 2>/dev/null | grep -q mCurrentFocus=Window' 2>/dev/null; do
  [ $((SECONDS-t)) -gt 150 ] && { echo "the UI did not come back"; exit 2; }; sleep 4
done
sleep 12
echo "UI back after $((SECONDS-t)) s; fatal signals: $($A shell 'logcat -d | grep -v adbd | grep -c "Fatal signal"')"
