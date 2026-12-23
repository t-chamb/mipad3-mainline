#!/bin/bash
# ubuntu-bench.sh LABEL [GEARS_ENV...]: Ubuntu on the tablet, over ssh: boot timing, package
# versions, memory and swap, failed units, error log lines (serial masked on the tablet),
# then es2gears full screen in the session with a 3 s GPU trace (trace-gears.sh) and the
# per-queue GPU job statistics (jobstat.py). Results in $OUT/ubuntu-LABEL/ (OUT: /mnt/aosp/logs/bench).
set -uo pipefail
L=${1:?label}; shift
B=$(dirname "$(readlink -f "$0")")
OUT=${OUT:-/mnt/aosp/logs/bench}/ubuntu-$L
mkdir -p "$OUT"
O=(-o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3 -o HostKeyAlias=mipad3-ubuntu)
SSH=(ssh "${O[@]}" root@10.77.0.2); SCP=(scp -q "${O[@]}")
"${SSH[@]}" 'sn=$(tr " " "\n" < /proc/cmdline | sed -n "s/^androidboot.serialno=//p"); mask() { if [ -n "$sn" ]; then sed "s/$sn/<serial>/g"; else cat; fi; }
echo "== kernel $(uname -r), up $(cut -d" " -f1 /proc/uptime) s, battery $(cat /sys/class/power_supply/bq27520-0/capacity 2>/dev/null)%"
echo "== boot"; systemd-analyze 2>&1; systemd-analyze blame --no-pager 2>&1 | head -15
echo "== critical chain"; systemd-analyze critical-chain --no-pager 2>&1 | head -20
echo "== packages"; dpkg-query -W -f "\${Package} \${Version}\n" mesa-cappu phoc phosh gnome-shell mutter 2>&1
echo "== sessions"; loginctl list-sessions --no-legend 2>&1
echo "== memory"; free -m; zramctl 2>&1; swapon --show 2>&1
echo "== sysctl"; sysctl vm.swappiness vm.page-cluster kernel.panic_on_oops kernel.hung_task_timeout_secs 2>&1
echo "== io"; cat /sys/block/mmcblk0/queue/scheduler /sys/block/mmcblk0/queue/wbt_lat_usec 2>&1
echo "== failed units"; systemctl --failed --no-legend --no-pager 2>&1
echo "== enabled services ($(systemctl list-unit-files --state=enabled --type=service --no-legend | wc -l))"
echo "== running processes ($(ps -e --no-headers | wc -l)), top RSS"; ps -eo rss=,comm= --sort=-rss | head -12
echo "== error lines this boot ($(journalctl -b -p err --no-pager -q | wc -l))"; journalctl -b -p err --no-pager -q | mask | cut -c1-200 | tail -25
echo "== gpu"; grep "^hwr" /sys/kernel/debug/dri/*/pvr_fw/status 2>/dev/null | head -2' < /dev/null > "$OUT/system.txt" 2>&1
# frames per second without protocol logging: 20 s full screen, es2gears prints every 5 s
# (an idle session has the output blanked: no frame callbacks until it is woken). The
# session's idle inhibitor is held for 90 s, the length of both runs: without touch
# input Phosh turns the panel off about 60 s after the session starts, which once fell
# into the trace below and left it empty.
"${SSH[@]}" "loginctl unlock-sessions; U='sudo -u #1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus'
\$U setsid -f gnome-session-inhibit --inhibit idle --reason ubuntu-bench sleep 90 >/dev/null 2>&1 < /dev/null
\$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode '<0>' >/dev/null 2>&1; sleep 1
\$U $* timeout 21 stdbuf -oL es2gears_wayland -fullscreen 2>&1 | grep -iE 'fps|error|fail'" < /dev/null > "$OUT/fps.txt" 2>&1
"${SCP[@]}" $B/trace-gears.sh root@10.77.0.2:/var/tmp/trace-gears.sh < /dev/null
"${SSH[@]}" "sh /var/tmp/trace-gears.sh /var/tmp/tg-$L $*" < /dev/null > "$OUT/gears.txt" 2>&1
"${SCP[@]}" root@10.77.0.2:/var/tmp/tg-$L/trace.txt root@10.77.0.2:/var/tmp/tg-$L/client.log "$OUT/" < /dev/null
python3 $B/jobstat.py "$OUT/trace.txt" > "$OUT/jobstat.txt" 2>&1
"${SSH[@]}" "rm -f /var/tmp/tg-$L/trace.txt /var/tmp/tg-$L/client.log /var/tmp/tg-$L/phoc.pid; rmdir /var/tmp/tg-$L" < /dev/null
echo "fps (no protocol log):"; cat "$OUT/fps.txt"
cat "$OUT/jobstat.txt"
echo "results: $OUT"
