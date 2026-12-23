#!/bin/bash
# los24-soak-start.sh LABEL HOURS: start a UI soak on LineageOS 24 (root adb over the USB
# link): android-ui-stress.sh plus the GPU-recovery watcher, the overlay-interrupt watcher
# and the hang capture, all detached on the tablet; logs in /data/local/tmp/LABEL. The
# host side is soak-monitor.sh LABEL HOURS (run it separately). Stop with
# los24-soak-stop.sh LABEL, which also puts back the two things changed here that outlive
# the soak: the stay-awake setting (persistent) and the kernel trace hangwatch.sh sets up
# (both saved in LABEL/before.txt). The tools are the work copies in /mnt/aosp/tmp/work
# (tools/ in the notes repository is a copy made by sync-from-work.sh, and can be behind).
set -euo pipefail
L=${1:?label}; H=${2:?hours}
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
W=/mnt/aosp/tmp/work
[ "$($A shell id -u | tr -d '\r')" = 0 ] || { echo "adbd is not root"; exit 1; }
for f in $W/android-ui-stress.sh $W/hwr-watch.sh $W/ovl-watch.sh $W/hangwatch.sh $W/stallcap.sh $W/gputrace-setup.sh; do
  $A push "$f" /data/local/tmp/ >/dev/null
done
S=$((H * 3600 + 1800))   # watchers outlive the soak, so their end-of-run line never looks like an event
$A shell "
set -e
D=/data/local/tmp/$L; mkdir -p \$D; rm -f /data/local/tmp/ui-stress-stop
ls -d /data/local/tmp/hang-2* /data/local/tmp/stall-2* 2>/dev/null && { echo 'old hang/stall captures present: move them first'; exit 1; }
mountpoint -q /sys/kernel/debug || mount -t debugfs debugfs /sys/kernel/debug
[ -r /sys/kernel/debug/dri/0/pvr_fw/status ] || { echo 'no pvr_fw/status'; exit 1; }
echo \"hwr at start: \$(grep '^hwr: ' /sys/kernel/debug/dri/0/pvr_fw/status)\" > \$D/start.txt
echo \"uptime \$(cut -d' ' -f1 /proc/uptime) kernel \$(uname -r)\" >> \$D/start.txt
TR=/sys/kernel/tracing; [ -d \$TR/events ] || mount -t tracefs tracefs \$TR
{ echo \"stayon=\$(settings get global stay_on_while_plugged_in)\"
  echo \"tracing_on=\$(cat \$TR/tracing_on)\"
  echo \"buffer_size_kb=\$(sed -E 's/.*expanded: ([0-9]+)\\)/\\1/' \$TR/buffer_size_kb)\"
  echo \"fw_trace_mask=\$(cat /sys/kernel/debug/dri/0/pvr_fw/trace_mask 2>/dev/null)\"; } > \$D/before.txt
input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; svc power stayon true
cd /data/local/tmp
setsid nohup sh hangwatch.sh > \$D/hangwatch.log 2>&1 < /dev/null &
setsid nohup sh hwr-watch.sh $S > \$D/hwr-watch.log 2>&1 < /dev/null &
setsid nohup sh ovl-watch.sh $S > \$D/ovl-watch.log 2> \$D/ovl-watch.err < /dev/null &
sleep 3
setsid nohup sh android-ui-stress.sh > \$D/ui-stress.log 2>&1 < /dev/null &
sleep 2; cat \$D/start.txt; ps -A -o PID,ARGS | grep -E '[a]ndroid-ui-stress|[h]angwatch|[h]wr-watch|[o]vl-watch'
" | tr -d '\r'
