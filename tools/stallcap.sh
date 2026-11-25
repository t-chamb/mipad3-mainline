#!/system/bin/sh
# Runs on the tablet (root) while something is stuck: `stallcap.sh begin` saves the
# kernel-side state (stacks of the threads that matter, interrupts, GPU and display
# state) without stopping the trace; `stallcap.sh end` stops the trace and saves it
# together with the logs. The directory is named in /data/local/tmp/stall-current.
T=/sys/kernel/tracing; C=/data/local/tmp/stall-current
stacks() {	# kernel stacks of every thread of the given pids
	for p in "$@"; do
		for t in /proc/$p/task/*; do
			[ -r $t/stack ] || continue
			echo "== pid $p tid ${t##*/} $(cat $t/comm 2>/dev/null) state $(grep -m1 State: $t/status 2>/dev/null | cut -f2)"
			cat $t/stack 2>/dev/null
		done
	done
}
case "$1" in
begin)
	# one capture at a time: several tests see the same stall
	mkdir /data/local/tmp/stall-lock 2>/dev/null || exit 0
	D=/data/local/tmp/stall-$(date +%Y%m%d-%H%M%S); mkdir -p $D; echo $D > $C; cd $D
	echo "stallcap begin: $2" > $T/trace_marker
	cat /proc/uptime > when; echo "$2" >> when
	cat /proc/interrupts > interrupts-1.txt
	G=/sys/bus/platform/devices/13000000.gpu/power
	echo "gpu $(cat $G/runtime_status) usage $(cat $G/runtime_usage 2>/dev/null)" > gpu-power.txt
	# kernel threads first (GPU interrupt thread, scheduler and commit workers), then the display stack
	stacks $(ps -A -o PID,PPID | awk '$2 == 2 { print $1 }') > stacks-kernel.txt 2>&1
	stacks $(pidof surfaceflinger) $(ps -A -o PID,NAME | grep -e composer | awk '{ print $1 }') $(pidof vk_pmrace) > stacks-display.txt 2>&1
	cat /proc/interrupts > interrupts-2.txt
	for d in 0 1; do cat /sys/kernel/debug/dri/$d/state > drm-state-$d.txt 2>/dev/null; done
	cat /sys/kernel/debug/dri/0/pvr_fw/trace_0 > fwtrace-0.txt 2>&1
	cat /sys/kernel/debug/dri/0/pvr_fw/status > fw-status-1.txt 2>/dev/null
	cat /sys/kernel/debug/dma_buf/bufinfo > dma_buf-bufinfo.txt 2>&1
	stacks $(pidof system_server) $(pidof com.android.systemui) > stacks-apps.txt 2>&1
	echo l > /proc/sysrq-trigger; echo w > /proc/sysrq-trigger
	cat /proc/interrupts > interrupts-3.txt; cat /proc/uptime >> when
	cat /sys/kernel/debug/dri/0/pvr_fw/status > fw-status-2.txt 2>/dev/null
	echo "stallcap begin done" > $T/trace_marker
	;;
end)
	D=$(cat $C 2>/dev/null); rm -f $C; [ -d "$D" ] || exit 0
	echo "stallcap end: $2" > $T/trace_marker
	echo 0 > $T/tracing_on
	cd $D; echo "end: $2" >> when; cat /proc/uptime >> when
	cat $T/trace > trace.txt
	cat /sys/kernel/debug/dri/0/pvr_fw/trace_0 > fwtrace-0-end.txt 2>&1
	cat /sys/kernel/debug/dri/0/pvr_fw/status > fw-status-end.txt 2>/dev/null
	dmesg > dmesg.txt
	logcat -d -b all -t 4000 > logcat.txt 2>&1
	echo done > complete; rmdir /data/local/tmp/stall-lock 2>/dev/null
	;;
esac
