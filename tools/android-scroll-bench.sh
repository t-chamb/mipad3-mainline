#!/bin/bash
# Frame times of a scrolling list under Android: opens Settings, scrolls its main list
# three times down and up with injected swipes, prints HWUI's frame statistics by stage
# (android-framestats.py) and goes back to the home screen. Root adb over the USB
# network link.
# usage: android-scroll-bench.sh [LABEL]    (the raw frame data goes to $OUT/framestats-LABEL.txt)
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; PKG=com.android.settings
OUT=${OUT:-/mnt/aosp/logs/bench}; L=${1:-run}; mkdir -p $OUT
$A shell 'input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; am force-stop com.android.settings; am start -W -a android.settings.SETTINGS >/dev/null 2>&1; sleep 4'
$A shell "dumpsys window 2>/dev/null | grep -m1 mCurrentFocus | grep -q $PKG" || { echo "Settings is not in front"; exit 1; }
# once without measuring: the first pass compiles shaders and faults the list in
$A shell 'SWX='${SWX:-760}'; input swipe $SWX 1400 ${SWX:-760} 900 500; input swipe $SWX 900 $SWX 1400 500; sleep 1'
$A shell "SWX=${SWX:-760}; dumpsys gfxinfo $PKG reset >/dev/null 2>&1; for i in 1 2 3; do input swipe $SWX 1400 $SWX 900 500; input swipe $SWX 900 $SWX 1400 500; done; dumpsys gfxinfo $PKG framestats" > $OUT/framestats-$L.txt 2>/dev/null
$A shell 'input keyevent KEYCODE_HOME'
python3 "$(dirname "$0")/android-framestats.py" < $OUT/framestats-$L.txt
grep -e '50th percentile' -e '90th percentile' -e '50th gpu' $OUT/framestats-$L.txt | tr '\n' ';'; echo
$A shell 'dumpsys SurfaceFlinger 2>/dev/null | grep -m1 "GLES:"' | cut -c1-100
