#!/system/bin/sh
# Runs on the tablet: screen off and on in a loop with short, varying pauses, until
# /data/local/tmp/sleepwake-stop exists or a stall capture has been taken. Logs the
# cycle count; leaves the screen on.
# usage: android-sleepwake-loop.sh [CYCLES]
N=${1:-100000}; i=0; rm -f /data/local/tmp/sleepwake-stop
while [ $i -lt $N ] && [ ! -e /data/local/tmp/sleepwake-stop ] && ! ls -d /data/local/tmp/stall-2* /data/local/tmp/hang-2* >/dev/null 2>&1; do
	input keyevent KEYCODE_SLEEP; usleep $(( (i * 370 % 1900 + 300) * 1000 ))
	input keyevent KEYCODE_WAKEUP; usleep $(( (i * 530 % 1700 + 800) * 1000 ))
	i=$((i + 1)); [ $((i % 50)) = 0 ] && echo "$(date +%T) $i cycles"
done
input keyevent KEYCODE_WAKEUP
echo "stopped after $i cycles"
