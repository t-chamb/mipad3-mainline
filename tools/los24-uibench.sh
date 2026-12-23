#!/bin/bash
# LineageOS 24 UI bench: the same scenarios before and after a change.
# usage: los24-uibench.sh LABEL [ROUNDS]     results in $OUT/LABEL/ (OUT: /mnt/aosp/logs/bench)
# Scenarios (each ROUNDS times): Settings list scroll, app drawer open/close, notification
# shade pull/close, recents open/close. Per scenario: SurfaceFlinger timestats (present
# intervals, client composition) and the app's gfxinfo (janky %, percentiles). Then cold
# starts of three apps and a composition snapshot of the home screen. Only runtime,
# non-persistent state is touched (timestats on/off, gfxinfo reset, force-stop, drop_caches),
# except the stay-awake setting (a persistent global setting), which is put back as it was.
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
L=${1:?label}; R=${2:-3}
OUT=${OUT:-/mnt/aosp/logs/bench}/$L
mkdir -p "$OUT"
sh_() { timeout 120 $A shell "$@" 2>/dev/null | tr -d '\r'; }
# drop_caches and the cgroup reads need root: a non-root adbd (after a reboot) would make
# the cold starts warm without any error showing
[ "$(sh_ 'id -u')" = 0 ] || { echo "adbd is not root: run adb root first"; exit 1; }
lvl=$(sh_ 'dumpsys battery' | awk '$1=="level:"{print $2; exit}')
[ "${lvl:-0}" -ge 30 ] || { echo "battery ${lvl}%: stop"; exit 1; }
{ sh_ 'uname -r; getprop ro.lineage.version; getprop vendor.hwc.drm.scale_with_gpu; getprop debug.sf.late.sf.duration'; echo "battery $lvl"; } > "$OUT/system.txt"
# stayon.txt: the stay-awake setting before (put back at the end), the screen-off timeout
sh_ 'input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; settings get global stay_on_while_plugged_in; svc power stayon true; settings get system screen_off_timeout' > "$OUT/stayon.txt"
sh_ 'input keyevent KEYCODE_HOME'; sleep 2

ts_begin() { sh_ 'dumpsys SurfaceFlinger --timestats -disable -clear >/dev/null; dumpsys SurfaceFlinger --timestats -enable >/dev/null'; }
ts_end() { sh_ 'dumpsys SurfaceFlinger --timestats -dump; dumpsys SurfaceFlinger --timestats -disable -clear >/dev/null' > "$1"; }
gfx_reset() { sh_ "dumpsys gfxinfo $1 reset >/dev/null"; }
gfx_dump() { sh_ "dumpsys gfxinfo $1" > "$2"; }

LAUNCHER=com.android.launcher3; SYSUI=com.android.systemui; SET=com.android.settings
# SCEN: which scenarios to run (default all four); COLD=0 skips the cold starts
SCEN=${SCEN:-settings drawer shade recents}
want() { case " $SCEN " in *" $1 "*) return 0;; esac; return 1; }
for i in $(seq 1 $R); do
  # Settings: open, one warm-up pass, then 3 down/up swipes measured
  if want settings; then
  sh_ "am force-stop $SET; am start -W -a android.settings.SETTINGS >/dev/null; sleep 3; input swipe 760 1400 760 900 500; input swipe 760 900 760 1400 500; sleep 1"
  gfx_reset $SET; ts_begin
  sh_ 'for k in 1 2 3; do input swipe 760 1500 760 700 400; input swipe 760 700 760 1500 400; done; sleep 1'
  ts_end "$OUT/ts-settings-$i.txt"; gfx_dump $SET "$OUT/gfx-settings-$i.txt"
  sh_ 'input keyevent KEYCODE_HOME'; sleep 2
  fi
  # app drawer: 3 open/close
  if want drawer; then
  gfx_reset $LAUNCHER; ts_begin
  sh_ 'for k in 1 2 3; do input swipe 768 1850 768 500 250; sleep 1.2; input keyevent KEYCODE_BACK; sleep 1.2; done'
  ts_end "$OUT/ts-drawer-$i.txt"; gfx_dump $LAUNCHER "$OUT/gfx-drawer-$i.txt"
  sh_ 'input keyevent KEYCODE_HOME'; sleep 1
  fi
  # notification shade: 3 pull/close
  if want shade; then
  gfx_reset $SYSUI; ts_begin
  sh_ 'for k in 1 2 3; do input swipe 768 10 768 1400 300; sleep 1.2; input swipe 768 1900 768 200 250; sleep 1.2; done'
  ts_end "$OUT/ts-shade-$i.txt"; gfx_dump $SYSUI "$OUT/gfx-shade-$i.txt"
  sh_ 'input keyevent KEYCODE_HOME'; sleep 1
  fi
  # recents: 3 open/close
  if want recents; then
  gfx_reset $LAUNCHER; ts_begin
  sh_ 'for k in 1 2 3; do input keyevent KEYCODE_APP_SWITCH; sleep 1.5; input keyevent KEYCODE_HOME; sleep 1.5; done'
  ts_end "$OUT/ts-recents-$i.txt"; gfx_dump $LAUNCHER "$OUT/gfx-recents-$i.txt"
  sh_ 'input keyevent KEYCODE_HOME'; sleep 2
  fi
done

# cold starts: 3 apps x 3, page cache dropped before each
[ "${COLD:-1}" = 0 ] || for app in com.android.settings/.Settings org.lineageos.jelly/.MainActivity com.android.deskclock/.DeskClock; do
  for k in 1 2 3; do
    sh_ "am force-stop ${app%%/*}; sync; echo 3 > /proc/sys/vm/drop_caches; sleep 2; am start -W -n $app | grep -E 'TotalTime|WaitTime'" | sed "s|^|$app $k |" >> "$OUT/coldstart.txt"
    sleep 2; sh_ 'input keyevent KEYCODE_HOME'; sleep 1
  done
done

# where things run and how the home screen is composed
sh_ 'input keyevent KEYCODE_HOME; sleep 3
p=$(pidof com.android.launcher3); echo "launcher $(grep -E ":(cpu|cpuset):" /proc/$p/cgroup | tr "\n" " ")"
p=$(pidof com.android.systemui); echo "systemui $(grep -E ":(cpu|cpuset):" /proc/$p/cgroup | tr "\n" " ")"
for c in top-app foreground background system-background restricted; do echo "cpuset $c $(cat /dev/cpuset/$c/cpus)"; done
echo "cgroup-denied $(logcat -d | grep -v " adbd " | grep -c "AddTidToCgroup failed")"
echo "hwc-erange $(logcat -d | grep -v " adbd " | grep -c "ret=-34")"
cat /sys/block/mmcblk0/queue/wbt_lat_usec 2>/dev/null | sed "s/^/wbt_lat_usec /"' > "$OUT/placement.txt"
sh_ 'dumpsys SurfaceFlinger' > "$OUT/sf-home.txt"
old=$(sed -n 1p "$OUT/stayon.txt")
case $old in
  ''|*[!0-9]*) sh_ 'svc power stayon false' ;;
  *) sh_ "settings put global stay_on_while_plugged_in $old" ;;
esac
echo "done: $OUT"
