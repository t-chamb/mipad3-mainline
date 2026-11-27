#!/system/bin/sh
# Runs on the tablet (root), detached: N suspend-to-idle cycles back to back, each ended
# by an RTC alarm S seconds ahead and the next begun G seconds after the wake (0: at
# once, so that every suspend starts while the host is still enumerating the gadget).
# With mtu3's trace events on. Stops at the first cycle after which the gadget is found
# deaf (checked only when G leaves time to see it) and at the end takes the full state.
# usage: rapid.sh TAG N S G [REPLUG]
TAG=$1; N=${2:-30}; S=${3:-4}; G=${4:-0}
O=/data/local/tmp/usbdiag; mkdir -p $O; LOG=$O/$TAG.log
U=/sys/class/udc/11271000.usb/state; R=/sys/module/mtu3/parameters/resume_replug
T=/sys/kernel/tracing
exec >$LOG 2>&1
[ -d $T/events ] || mount -t tracefs tracefs $T
[ -n "$5" ] && [ -e $R ] && echo $5 > $R
echo 0 > $T/tracing_on; echo > $T/trace; echo 4096 > $T/buffer_size_kb
echo 1 > $T/events/mtu3/enable 2>/dev/null || echo "no mtu3 trace events"
echo 1 > $T/tracing_on
echo "start: $(date +%T) replug $(cat $R 2>&1) udc $(cat $U) irq $(grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}')"
echo 2 > /sys/module/mtk_wdt/parameters/suspend_guard
ok=0; busy=0; i=0; dead=0
while [ $i -lt $N ]; do i=$((i+1))
	echo 0 > /sys/class/rtc/rtc0/wakealarm; echo +$S > /sys/class/rtc/rtc0/wakealarm
	if echo freeze > /sys/power/state 2>/dev/null; then ok=$((ok+1)); else busy=$((busy+1)); fi
	# "sweep": the gap goes through the time the host needs to notice the pull-up, reset
	# the port and start asking for descriptors
	if [ "$G" = sweep ]; then set -- 0.10 0.14 0.18 0.22 0.26 0.30 0.34 0.38 0.45 0.55; shift $(( (i - 1) % 10 )); g=$1; else g=$G; fi
	if [ "$g" != 0 ]; then
		sleep $g; q=$(grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}')
		echo "cycle $i gap $g: udc $(cat $U) irq $q (+$((q - ${qp:-q})))"
		# two wakes in a row without a single interrupt from the controller: it is deaf, stop here
		[ "$q" = "${qp:-x}" ] && dead=$((dead + 1)) || dead=0
		qp=$q; [ $dead -ge 2 ] && { echo "DEAF at cycle $i"; break; }
	fi
done
echo 1 > /sys/module/mtk_wdt/parameters/suspend_guard
echo "cycles: $ok slept, $busy refused; irq $(grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}')"
t=0; for d in 2 3 5 10; do sleep $d; t=$((t+d)); echo "after $t s awake: udc $(cat $U) irq $(grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}')"; done
echo 0 > $T/tracing_on
cat $T/trace | tail -400 > $O/$TAG.trace
dmesg | grep -E "mtu3|xhci|usb-conn|PM: suspend (entry|exit)|PM: Some devices|ip sleep|failed to" | tail -120 > $O/$TAG.dmesg
sh /data/local/tmp/usbdiag/usb-state.sh $TAG-end
echo "done: $(date +%T) udc $(cat $U)"
