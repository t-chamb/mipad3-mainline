#!/system/bin/sh
# Runs on the tablet (root): cold-starts a few applications N times, scrolling a little
# in each, and counts what the GPU firmware had to recover from (hardware recovery
# counter of pvr_fw/status) and fatal signals. For a driver that faults in the first
# frames of a new context.
# usage: android-coldstart-loop.sh [N]
N=${1:-30}; S=/sys/kernel/debug/dri/0/pvr_fw/status
hwr() { grep "^hwr: " $S | cut -d" " -f3; }
h0=$(hwr); logcat -c; i=0
while [ $i -lt $N ]; do
	for a in com.android.settings/.Settings org.lineageos.jelly/.MainActivity com.android.deskclock/.DeskClock; do
		am force-stop ${a%%/*}; am start -W -n $a >/dev/null 2>&1; sleep 1
		input swipe 280 1400 280 700 200; input swipe 280 700 280 1400 200
	done
	input keyevent KEYCODE_HOME; i=$((i + 1))
done
echo "$N rounds: GPU recoveries $(( $(hwr) - h0 )), fatal signals $(logcat -d | grep -v adbd | grep -c 'Fatal signal'), async=$(getprop mesa.pvr.async.submit), driver $(md5sum /vendor/lib64/hw/vulkan.powervr.so | cut -c1-12)"
grep "^hwr\[" $S | tail -4 | cut -c1-110
