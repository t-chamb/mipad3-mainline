#!/system/bin/sh
# Runs on the tablet (root): watches the GPU firmware's hardware-recovery counter
# (pvr_fw/status) and, when it moves, writes down which process the faulting job
# belonged to while that process may still be there, with the kernel's messages.
# usage: hwr-watch.sh SECONDS
S=/sys/kernel/debug/dri/0/pvr_fw/status
hwr() { grep "^hwr: " $S | cut -d" " -f3; }
end=$(( $(cut -d. -f1 /proc/uptime) + $1 )); last=$(hwr)
# the file is briefly absent while debugfs is being set up for tracing
while [ -z "$last" ]; do sleep 1; last=$(hwr); done
while [ $(cut -d. -f1 /proc/uptime) -lt $end ]; do
	sleep 2; c=$(hwr)
	[ -z "$c" ] || [ "$c" = "$last" ] && continue
	echo "== uptime $(cut -d' ' -f1 /proc/uptime): recoveries $last -> $c"
	for p in $(grep "^hwr\[" $S | sed 's/.* pid \([0-9]*\) .*/\1/' | sort -u); do
		echo "pid $p: $(cat /proc/$p/cmdline 2>/dev/null | tr '\0' ' ') threads: $(ls /proc/$p/task 2>/dev/null | wc -l)"
	done
	grep "^hwr\[" $S | tail -3 | cut -c1-120
	dmesg | grep -A4 "context reset notification" | tail -12 | cut -c1-150
	echo "front: $(dumpsys activity activities 2>/dev/null | grep -m1 topResumedActivity | cut -c1-120)"
	last=$c
done
echo "watched $1 s: recoveries now $(hwr)"
