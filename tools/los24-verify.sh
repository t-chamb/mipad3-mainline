#!/bin/bash
# los24-verify.sh: after booting a new boot image or vendor image, check that each change
# landed. WANT_KERNEL (uname -r), WANT_GLES (the git id in SurfaceFlinger's GLES line) and
# WANT_VK (the first 16 hex digits of vulkan.powervr.so's sha256) are printed beside what
# the tablet reports, when set.
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
want() { [ -n "$1" ] && echo " (want $1)"; }
sh_() { timeout 60 $A shell "$@" 2>/dev/null | tr -d '\r'; }
sh_ "WK='$(want "${WANT_KERNEL:-}")' WG='$(want "${WANT_GLES:-}")' WV='$(want "${WANT_VK:-}")'"'
input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; sleep 1
logcat -d | grep -v " adbd " > /data/local/tmp/lc.txt
echo "== kernel: $(uname -r)$WK"
echo "== GLES: $(dumpsys SurfaceFlinger | grep -m1 "^GLES:")$WG"
echo "== vulkan driver: $(sha256sum /vendor/lib64/hw/vulkan.powervr.so | cut -c1-16)$WV"
echo "== boot: $(getprop sys.boot_completed) uptime $(cut -d" " -f1 /proc/uptime)s"
echo "== props"
for p in vendor.hwc.drm.scale_with_gpu debug.sf.use_phase_offsets_as_durations debug.sf.late.sf.duration debug.sf.late.app.duration dalvik.vm.heapgrowthlimit dalvik.vm.heapminfree dalvik.vm.heapmaxfree dalvik.vm.heaptargetutilization; do echo "  $p=$(getprop $p)"; done
echo "== cpusets"
for c in top-app foreground background system-background restricted; do echo "  $c $(cat /dev/cpuset/$c/cpus)"; done
echo "== task_profiles on vendor: $(ls /vendor/etc/task_profiles.json 2>&1)"
echo "== io: scheduler $(cat /sys/block/mmcblk0/queue/scheduler) wbt_lat_usec $(cat /sys/block/mmcblk0/queue/wbt_lat_usec 2>&1)"
echo "== kernel config"; zcat /proc/config.gz | grep -E "CONFIG_BLK_WBT=|CONFIG_BLK_CGROUP_IOPRIO="
echo "== placement"
for n in com.android.launcher3 com.android.systemui surfaceflinger android.hardware.graphics.composer3-service.drm android.hardware.graphics.allocator-service.minigbm; do
  p=$(pidof $n | cut -d" " -f1); [ -n "$p" ] && echo "  $n: $(grep -E ":(cpu|cpuset):" /proc/$p/cgroup | tr "\n" " ")"
done
echo "== logcat counts"
echo "  AddTidToCgroup failed: $(grep -c "AddTidToCgroup failed" /data/local/tmp/lc.txt)"
echo "  hwc ret=-34 (ERANGE): $(grep -c "ret=-34" /data/local/tmp/lc.txt)"
echo "  avc denied: $(grep -c "avc:  denied" /data/local/tmp/lc.txt)"
echo "  crashes (Java, native) / ANR: $(logcat -d -b crash | grep -c "FATAL EXCEPTION"), $(logcat -d -b crash | grep -c "Fatal signal") / $(grep -c "ANR in" /data/local/tmp/lc.txt)"
echo "== denials (unique)"; grep "avc:  denied" /data/local/tmp/lc.txt | sed -E "s/.*denied  \{ ([^}]*)\}.*scontext=u:r:([^:]*):.*tcontext=u:[^:]*:([^:]*):.*tclass=([a-z_]*).*/  \2 -> \3 \4 {\1}/" | sort | uniq -c | sort -rn | head -15
echo "== GPU (dmesg pvr lines, last 5)"; dmesg | grep -iE "pvr|powervr" | tail -5
echo "== dmesg warnings"; dmesg | grep -iE "WARNING|BUG:|Oops|error" | grep -viE "firmware: failed to load|ignoring|msdc_track_cmd_data" | tail -15
echo "== SF composition (home)"
input keyevent KEYCODE_HOME; sleep 3
dumpsys SurfaceFlinger > /data/local/tmp/sf.txt
sed -n "/HWC layers (top to bottom)/,/^Window Infos/p" /data/local/tmp/sf.txt | sed "1d;\$d" | grep -vE "^-+$|Layer name|Z \|" | paste - - | sed -E "s/ +/ /g" | cut -c1-140
grep -E "^ +(app|early app|GL early app) (phase|duration)" /data/local/tmp/sf.txt
rm -f /data/local/tmp/sf.txt /data/local/tmp/lc.txt
'
