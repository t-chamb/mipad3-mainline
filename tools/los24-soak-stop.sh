#!/bin/bash
# los24-soak-stop.sh LABEL: stop a soak started by los24-soak-start.sh and report on it: rounds,
# GPU recoveries (watcher log and counter), overlay watcher, hang/stall captures, crashes and
# ANRs, kernel warnings, battery. Copies the logs to $OUT/LABEL-logs/ (OUT: /mnt/aosp/logs/bench). Puts back what
# los24-soak-start.sh saved in LABEL/before.txt: the stay-awake setting and the kernel trace
# state (hangwatch.sh leaves its trace running: 16 MiB per CPU, events, kprobes, the GPU
# firmware's trace mask).
set -uo pipefail
L=${1:?label}
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
OUT=${OUT:-/mnt/aosp/logs/bench}/$L-logs
mkdir -p "$OUT"
[ "$($A shell id -u | tr -d '\r')" = 0 ] || { echo "adbd is not root"; exit 1; }
$A shell "touch /data/local/tmp/ui-stress-stop; sleep 30; pkill -f '[h]angwatch.sh'; pkill -f '[h]wr-watch.sh'; pkill -f '[o]vl-watch.sh'; sleep 1
ps -A -o PID,ARGS | grep -E '[a]ndroid-ui-stress|[h]angwatch|[h]wr-watch|[o]vl-watch' || echo 'all soak processes stopped'
TR=/sys/kernel/tracing; B=/data/local/tmp/$L/before.txt
echo 0 > \$TR/tracing_on; echo 0 > \$TR/events/enable; echo 0 > \$TR/events/kprobes/enable 2>/dev/null; echo > \$TR/kprobe_events 2>/dev/null; echo > \$TR/trace
if [ -f \$B ]; then
  stayon=\$(sed -n 's/^stayon=//p' \$B); case \$stayon in ''|*[!0-9]*) svc power stayon false;; *) settings put global stay_on_while_plugged_in \$stayon;; esac
  kb=\$(sed -n 's/^buffer_size_kb=//p' \$B); [ -n \"\$kb\" ] && echo \$kb > \$TR/buffer_size_kb
  m=\$(sed -n 's/^fw_trace_mask=//p' \$B); [ -n \"\$m\" ] && echo \$m > /sys/kernel/debug/dri/0/pvr_fw/trace_mask
  [ \"\$(sed -n 's/^tracing_on=//p' \$B)\" = 1 ] && echo 1 > \$TR/tracing_on
  echo \"put back: stay-awake \$(settings get global stay_on_while_plugged_in), trace buffer \$(cat \$TR/buffer_size_kb) KB, tracing_on \$(cat \$TR/tracing_on)\"
else
  svc power stayon false; echo 'no before.txt: stay-awake off, trace stopped'
fi" | tr -d '\r'
$A shell "D=/data/local/tmp/$L
echo \"== \$(cat \$D/start.txt | tr '\n' ' ')\"
echo \"== now: uptime \$(cut -d' ' -f1 /proc/uptime), \$(grep '^hwr: ' /sys/kernel/debug/dri/0/pvr_fw/status), battery \$(cat /sys/class/power_supply/bq27520-0/capacity)%\"
echo \"== stress: \$(tail -1 \$D/ui-stress.log)\"
echo \"== hwr-watch lines: \$(grep -c . \$D/hwr-watch.log); ovl-watch.log lines: \$(grep -c . \$D/ovl-watch.log); ovl-watch.err lines: \$(grep -c . \$D/ovl-watch.err 2>/dev/null)\"
echo \"== hang/stall captures: \$(ls -d /data/local/tmp/hang-2* /data/local/tmp/stall-2* 2>/dev/null | wc -l)\"
logcat -d | grep -v ' adbd ' > /data/local/tmp/soak-lc.txt
echo \"== crashes in the crash buffer (Java, native): \$(logcat -d -b crash | grep -c 'FATAL EXCEPTION'), \$(logcat -d -b crash | grep -c 'Fatal signal'); ANR in: \$(grep -c 'ANR in' /data/local/tmp/soak-lc.txt); watchdog: \$(grep -c 'WATCHDOG KILLING' /data/local/tmp/soak-lc.txt) (logcat from \$(sed -n '2p' /data/local/tmp/soak-lc.txt | cut -c1-18))\"
echo \"== drmhwc errors: \$(grep -c 'E drmhwc' /data/local/tmp/soak-lc.txt); fb errors: \$(grep -c 'could not create drm fb' /data/local/tmp/soak-lc.txt); ERANGE: \$(grep -c 'ret=-34' /data/local/tmp/soak-lc.txt)\"
rm -f /data/local/tmp/soak-lc.txt
echo \"== dropbox (crashes, ANRs, tombstones, watchdog; whole history, last 10):\"; dumpsys dropbox | grep -E 'app_anr|app_crash|app_native_crash|TOMBSTONE|watchdog|SYSTEM_RESTART|kernel_panic' | tail -10
echo \"== dmesg warnings:\"; dmesg | grep -iE 'WARNING|BUG:|Oops|error|timeout|hung' | grep -viE 'firmware: failed to load|ignoring|msdc_track_cmd_data' | tail -12" | tr -d '\r' | tee "$OUT/report.txt"
for f in start.txt ui-stress.log hwr-watch.log ovl-watch.log ovl-watch.err ovl-watch.first.log hangwatch.log; do
  $A pull /data/local/tmp/$L/$f "$OUT/" >/dev/null 2>&1
done
echo "logs: $OUT"
