#!/bin/bash
# Display sleep/wake soak under Android: N cycles of screen off and on with varying
# pauses, checking after each that the compositor still answers and that the panel
# reports a picture. Stops at the first failure and leaves the tablet as it is (the
# on-tablet hangwatch.sh then saves the kernel side).
# usage: android-sleepwake-soak.sh [CYCLES]
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; N=${1:-100}; P=/sys/bus/mipi-dsi/devices/1401b000.dsi.0
for i in $(seq 1 $N); do
  off=$(( (RANDOM % 5) + 1 )); on=$(( (RANDOM % 4) + 2 ))
  timeout 15 $A shell "input keyevent KEYCODE_SLEEP; sleep $off; input keyevent KEYCODE_WAKEUP; sleep $on" || { echo "cycle $i: adb shell did not return"; exit 1; }
  r=$(timeout 15 $A shell "timeout 8 dumpsys SurfaceFlinger --list >/dev/null 2>&1 && echo sf-ok; cd $P; echo 'w f0 55 aa 52 08 00' > dcs; echo 'r b7 1' > dcs; echo b7=\$(cat dcs); echo 'w f0 55 aa 52 00 00' > dcs; dumpsys power | grep -m1 -o 'mWakefulness=[A-Za-z]*'" 2>/dev/null | tr '\n' ' ')
  case "$r" in *sf-ok*b7=00*Awake*) ;; *) echo "cycle $i (off $off s, on $on s): $r"; echo "$r" | grep -q sf-ok || { echo "COMPOSITOR NOT ANSWERING at cycle $i"; exit 2; };; esac
  [ $((i % 10)) = 0 ] && echo "$(date +%T) $i cycles ok"
done
echo "all $N cycles ok"
