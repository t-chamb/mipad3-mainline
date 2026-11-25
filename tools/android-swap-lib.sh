#!/bin/bash
# Try rebuilt vendor libraries on the running Android without rebuilding the vendor
# image: stop the framework, bind-mount each new file over the installed one, start the
# framework again and wait for the UI. Gone at the next reboot.
# usage: android-swap-lib.sh LOCAL_FILE /vendor/PATH [LOCAL_FILE /vendor/PATH ...]
#        android-swap-lib.sh --undo /vendor/PATH...     (back to the installed files)
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
[ $# -ge 2 ] || { echo "usage: $0 LOCAL_FILE /vendor/PATH [...] | --undo /vendor/PATH..."; exit 1; }
$A shell "stop; sleep 2"
if [ "$1" = --undo ]; then
  shift; for T in "$@"; do $A shell "umount -D $T 2>/dev/null; md5sum $T | cut -c1-12"; done
else
  while [ $# -ge 2 ]; do
    F=$1; T=$2; shift 2; N=/data/local/tmp/swap-$(basename $T)
    $A shell "umount -D $T 2>/dev/null; true"
    $A push "$F" $N >/dev/null 2>&1 || { echo "push of $F failed"; $A shell start; exit 1; }
    $A shell "chmod 644 $N; chcon --reference=$T $N 2>/dev/null; mount -o bind $N $T && echo \"$T \$(md5sum $T | cut -c1-12)\""
  done
fi
$A shell "logcat -c; start"
t=$SECONDS
until $A shell 'dumpsys window 2>/dev/null | grep -q mCurrentFocus=Window' 2>/dev/null; do
  [ $((SECONDS-t)) -gt 150 ] && { echo "the UI did not come back"; exit 2; }; sleep 4
done
sleep 12
echo "UI back after $((SECONDS-t)) s; fatal signals: $($A shell 'logcat -d | grep -v adbd | grep -c "Fatal signal"')"
