#!/system/bin/sh
# Runs on the tablet (root), detached, on the debug kernel: suspend/resume the devices
# (pm_test=devices, no real sleep) again and again, each time taking the USB port down a
# chosen time after the host's bus reset number R, and stops at the first cycle that
# leaves the controller deaf, with the full state dumped and nothing cured.
# usage: cut.sh TAG R FROM_US TO_US STEP_US [ROUNDS [MODE]]
#   MODE 0: a real device suspend; 1: only the pull-up is taken away for a second; 2: the
#   pull-up and the port power-down, PHY and clocks left on (see the debug code in mtu3_core.c)
TAG=$1; R=$2; FROM=$3; TO=$4; STEP=$5; ROUNDS=${6:-1}; MODE=${7:-0}
O=/data/local/tmp/usbdiag; LOG=$O/$TAG.log; M=/sys/module/mtu3/parameters; T=/sys/kernel/tracing
irq() { grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}'; }
exec >$LOG 2>&1
[ -d $T/events ] || mount -t tracefs tracefs $T
echo 0 > $M/resume_replug
echo 0 > $T/tracing_on; echo > $T/trace; echo 8192 > $T/buffer_size_kb; echo 1 > $T/events/mtu3/enable; echo 1 > $T/tracing_on
echo devices > /sys/power/pm_test; echo 1 > /sys/module/suspend/parameters/pm_test_delay
# one plain cycle first, so that every aimed suspend follows a fresh pull-up
echo 0 > $M/dbg_cut_reset; echo freeze > /sys/power/state 2>/dev/null
echo $R > $M/dbg_cut_reset; echo $MODE > $M/dbg_cut_mode
echo "start $(date +%T): mode $MODE, reset $R, delays $FROM..$TO step $STEP us, $ROUNDS round(s); udc $(cat /sys/class/udc/11271000.usb/state)"
n=0; r=0; deaf=0
while [ $r -lt $ROUNDS ] && [ $deaf = 0 ]; do r=$((r+1)); d=$FROM
	while [ $d -le $TO ] && [ $deaf = 0 ]; do
		echo $d > $M/dbg_cut_delay_us; m0=$(cat $M/dbg_cut_missed); n=$((n+1))
		echo freeze > /sys/power/state 2>/dev/null; rc=$?
		m1=$(cat $M/dbg_cut_missed)
		if [ $m1 != $m0 ]; then
			# the reset this suspend waited for never came: is the controller deaf?
			a=$(irq); sleep 6; b=$(irq)
			echo "cycle $n delay $d: NO RESET before the suspend; interrupts in the next 6 s: $((b-a)); udc $(cat /sys/class/udc/11271000.usb/state)"
			[ $a = $b ] && deaf=1
		else
			[ $rc != 0 ] && [ $MODE = 0 ] && echo "cycle $n delay $d: refused (rc $rc), retried" && continue
		fi
		d=$((d + STEP))
	done
done
echo 0 > $M/dbg_cut_reset; echo 0 > $M/dbg_cut_mode; echo none > /sys/power/pm_test
echo 0 > $T/tracing_on; tail -600 $T/trace > $O/$TAG.trace
dmesg | grep -E "mtu3|usb-conn|PM: suspend (entry|exit)|PM: Some devices" | tail -400 > $O/$TAG.dmesg
[ $deaf = 1 ] && echo "DEAF after cycle $((n-1)) (the cycle before the one that saw no reset)" || echo "not deaf after $n cycles"
sh $O/usb-state.sh $TAG-end
echo "done $(date +%T): udc $(cat /sys/class/udc/11271000.usb/state)"
