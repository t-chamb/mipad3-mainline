#!/bin/bash
# Host side of cut.sh: start it on the tablet, wait until the tablet's USB link has been
# quiet for 20 s, fetch the logs and print where the cuts landed.
# usage: runcut.sh TAG R FROM_US TO_US STEP_US [ROUNDS]
# When adb does not come back it restarts adbd through tools/spike-shell.py, called at its
# path on the machine this was written on.
export ANDROID_ADB_SERVER_PORT=5038
W=${ADB_WIFI:?set ADB_WIFI to host:5555 of the tablet on the wireless network}; D=$(cd "$(dirname "$0")" && pwd); T=/data/local/tmp/usbdiag; TAG=$1
conn() { for i in 1 2 3 4 5 6; do [ "$(timeout 6 adb -s $W get-state 2>/dev/null)" = device ] && return 0; adb disconnect $W >/dev/null 2>&1; timeout 6 adb connect $W >/dev/null 2>&1; sleep 2; done; return 1; }
conn || { echo "no adb to the tablet over Wi-Fi"; exit 1; }
timeout 10 adb -s $W shell "nohup sh $T/cut.sh $* </dev/null >/dev/null 2>&1 &"
t0=$SECONDS; last=""; quiet=0
while [ $((SECONDS-t0)) -lt 900 ]; do sleep 5; c=$(sudo -n dmesg | grep "usb 3-2: new high-speed" | tail -1 | cut -c1-16); [ "$c" = "$last" ] && quiet=$((quiet+1)) || quiet=0; last=$c; [ $quiet -ge 4 ] && [ $((SECONDS-t0)) -gt 40 ] && break; done
echo "USB quiet after $((SECONDS-t0)) s; on the PC: $(lsusb | grep -c 0525:) gadget(s)"
conn || { sudo -n python3 -I -u /mnt/aosp/tmp/work/spike-shell.py --wait 15 --timeout 20 'setprop service.adb.root 1; setprop ctl.restart adbd; echo rc=$?' 2>&1 | tail -1; sleep 8; conn || { sleep 10; conn; }; }
for f in $TAG.log $TAG.dmesg $TAG.trace $TAG-end.txt; do timeout 20 adb -s $W pull $T/$f $D/runs/ >/dev/null 2>&1; done
tail -4 $D/runs/$TAG.log | cut -c1-170
echo "cuts landed (us after the reset): $(grep "dbg cut: taking" $D/runs/$TAG.dmesg | sed -E 's/.*down ([0-9-]+) us after.*/\1/' | sort -n | tr '\n' ' ' | cut -c1-900)"
echo "refused for no reset: $(grep -c "no reset" $D/runs/$TAG.dmesg); NO RESET lines: $(grep -c "NO RESET" $D/runs/$TAG.log)"
