#!/system/bin/sh
# Tablet side of the sleep tests (LineageOS 24 on the mainline kernel, as root).
# Started detached by sleep-test.sh on the host; everything goes to $LOG, which the
# host reads when the USB link is back. NOT RUN YET: written from the sources.
#
#   sleep-ontablet.sh pre                    state report + RTC alarm interrupt while awake
#   sleep-ontablet.sh pmtest LEVEL           LEVEL = freezer | devices | platform (pm_test)
#   sleep-ontablet.sh s2idle SECONDS [GUARD] one suspend-to-idle ended by an RTC alarm
#   sleep-ontablet.sh auto SECONDS           Android suspends by itself for SECONDS
#   sleep-ontablet.sh drain MINUTES [1cpu]   battery drain asleep, charger input off
#
# Needs in the kernel: CONFIG_PM_DEBUG (pm_test, pm_print_times, pm_debug_messages),
# mtk_wdt.suspend_guard (kernel/0001), the mtu3 fix (kernel/0002).
#
# Every stage that suspends arms a dead-man first: if the host has not created $OK
# within DEADMAN seconds of awake time (time asleep does not count), the tablet
# restarts itself (reboot, then sysrq b). A tablet that wakes with a dead USB link
# therefore comes back without anybody touching it.
D=/data/local/tmp
LOG=$D/sleep-test.log
OK=$D/sleep-host-ok.$$		# the host creates this file, named by the "token" line in the log
DEADMAN=${DEADMAN:-150}
P=/sys/power
WD=/sys/module/mtk_wdt/parameters/suspend_guard
RTC=/sys/class/rtc/rtc0
CHG=/sys/class/power_supply/bq24190-charger
GAUGE=/sys/class/power_supply/bq27520-0

[ "$(id -u)" = 0 ] || { echo "run as root (adb root)"; exit 1; }
exec >>$LOG 2>&1
say() { echo "$(date +%T) up=$(cut -d' ' -f1 /proc/uptime) $*"; }
put() { [ -e "$2" ] && echo "$1" > "$2" || echo "  (no $2)"; }
irqs() { grep -E "mt6397-(rtc|pmic)|mtk-pmic-keys|bq24190|brcmf_oob|mt6779-keypad|Cover" /proc/interrupts | awk '{n=0; for (i=2; i<=NF && $i ~ /^[0-9]+$/; i++) n+=$i; print "  irq " $NF " count " n}'; }
stats() { echo "  suspend_stats: success $(cat $P/suspend_stats/success) fail $(cat $P/suspend_stats/fail) last_failed_dev '$(cat $P/suspend_stats/last_failed_dev)' errno $(cat $P/suspend_stats/last_failed_errno) step '$(cat $P/suspend_stats/last_failed_step)'"; }
active() { for w in /sys/class/wakeup/wakeup*; do [ "$(cat $w/active_time_ms 2>/dev/null)" != 0 ] && echo "  active wakeup source: $(cat $w/name)"; done; echo "  wake_lock: $(cat $P/wake_lock)"; }
guard_pid() { grep -l cappu-charge /proc/[0-9]*/comm 2>/dev/null | cut -d/ -f3 | head -1; }

deadman() {
	say "token $$"
	( sleep $DEADMAN
	  [ -e $OK ] && exit 0
	  echo "$(date +%T) DEADMAN: host did not come back in $DEADMAN s awake, restarting" >>$LOG
	  # no sync in the way (it never returns on storage that did not resume), and the
	  # last step is a shell builtin: it works when nothing can be executed any more
	  reboot; sleep 20; echo b > /proc/sysrq-trigger ) &
}

debug_on() {
	put N /sys/module/printk/parameters/console_suspend	# ramoops keeps recording through the transition
	put 7 /proc/sys/kernel/printk
	put 1 $P/pm_print_times
	put 1 $P/pm_debug_messages
}
debug_off() {
	put Y /sys/module/printk/parameters/console_suspend
	put 4 /proc/sys/kernel/printk
	put 0 $P/pm_print_times
	put 0 $P/pm_debug_messages
	put none $P/pm_test
	put 1 $WD
}

alarm_in() { echo 0 > $RTC/wakealarm 2>/dev/null; echo "+$1" > $RTC/wakealarm || say "FAIL: cannot set the RTC alarm"; }

case "$1" in
pre)
	say "=== pre: $(uname -r), state '$(cat $P/state)', mem_sleep '$(cat $P/mem_sleep)', pm_test '$(cat $P/pm_test 2>&1)'"
	echo "  watchdog suspend_guard: $(cat $WD 2>&1)   charger hiz: $(cat $CHG/f_en_hiz 2>&1)   cpus online: $(cat /sys/devices/system/cpu/online)"
	stats; active; irqs
	say "RTC alarm in 5 s, tablet stays awake"
	alarm_in 5; sleep 8; irqs
	say "pre done: the mt6397-rtc and mt6397-pmic counts must each be one higher than above"
	;;
pmtest)
	case "$2" in freezer|devices|platform) ;; *) say "pmtest: freezer, devices or platform"; exit 1;; esac
	say "=== pmtest $2"; stats; deadman; debug_on
	put "$2" $P/pm_test; sync
	echo freeze > $P/state; rc=$?
	debug_off
	say "pmtest $2: write returned $rc (0 = the kernel came back by itself after its 5 s wait)"; stats
	dmesg | grep -E "PM: |ip sleep|pullup|mtu3.*(suspend|resume)|failed to (suspend|resume)|pvr|brcmfmac.*(susp|resum)" | tail -25
	;;
s2idle)
	S=${2:-10}; G=${3:-2}
	[ "$G" = 2 ] && [ "$S" -gt 20 ] && { say "s2idle: with the watchdog running (guard 2) the sleep must stay under 20 s"; exit 1; }
	say "=== s2idle $S s, watchdog guard $G"; stats; irqs; deadman; debug_on
	put "$G" $WD
	alarm_in "$S"; t0=$(date +%s); sync
	echo freeze > $P/state; rc=$?
	t1=$(date +%s); debug_off
	say "s2idle: write returned $rc after $((t1 - t0)) s of wall clock (asked for $S), wake-up irq $(cat $P/pm_wakeup_irq 2>&1)"; stats; irqs
	dmesg | grep -E "PM: |ip sleep|pullup|failed to (suspend|resume)|Triggering wakeup" | tail -25
	;;
auto)
	S=${2:-60}; before=$(cat $P/suspend_stats/success)
	say "=== auto: Android may suspend for $S s (screen off, bring-up lock released)"; stats; active; deadman
	put 1 $WD
	g=$(guard_pid); [ -n "$g" ] && kill -USR1 $g && say "charge guard $g told to let go of cappu-charging"
	input keyevent KEYCODE_SLEEP
	alarm_in "$S"; sync
	echo cappu-bringup > $P/wake_unlock
	# blocks until the alarm interrupt, through every sleep in between
	dd if=/dev/rtc0 of=/dev/null bs=8 count=1 2>/dev/null || { say "no blocking read on /dev/rtc0, waiting $S s of awake time instead"; sleep "$S"; }
	echo cappu-bringup > $P/wake_lock
	[ -n "$g" ] && kill -USR2 $g
	input keyevent KEYCODE_WAKEUP
	say "auto: $(( $(cat $P/suspend_stats/success) - before )) successful suspends in the window"; stats; active
	dmesg | grep -E "PM: suspend (entry|exit)|failed to (suspend|resume)|ip sleep" | tail -12
	;;
drain)
	M=${2:-10}; ONE=$3
	say "=== drain: $M min asleep, charger input off (HIZ)${ONE:+, cpus 1-5 offline}"; stats; deadman
	put 1 $WD
	[ -n "$ONE" ] && for c in 1 2 3 4 5; do echo 0 > /sys/devices/system/cpu/cpu$c/online; done
	input keyevent KEYCODE_SLEEP; sleep 3
	put 1 $CHG/f_en_hiz; sleep 20
	q0=$(cat $GAUGE/charge_now); i0=$(cat $GAUGE/current_now); t0=$(date +%s)
	alarm_in $((M * 60)); sync
	echo freeze > $P/state; rc=$?
	t1=$(date +%s); q1=$(cat $GAUGE/charge_now)
	put 0 $CHG/f_en_hiz
	[ -n "$ONE" ] && for c in 1 2 3 4 5; do echo 1 > /sys/devices/system/cpu/cpu$c/online; done
	input keyevent KEYCODE_WAKEUP
	dt=$((t1 - t0)); [ $dt -gt 0 ] || dt=1
	say "drain: write returned $rc; $dt s; charge $q0 -> $q1 uAh; average $(( (q0 - q1) * 36 / dt / 10 )) mA (awake just before: $i0 uA); wake-up irq $(cat $P/pm_wakeup_irq 2>&1)"
	say "drain: charger hiz now $(cat $CHG/f_en_hiz) (must be 0), cpus online $(cat /sys/devices/system/cpu/online)"
	;;
autodrain)
	# Android's own suspends for M minutes of wall clock with the charger's input off:
	# the average current over the window, and how much of the window was spent asleep
	# (boot time runs through a sleep, the monotonic clock does not).
	M=${2:-15}; AWAKE=$3
	mono() { awk '/^now at/ {print int($3 / 1000000000); exit}' /proc/timer_list; }
	boot() { cut -d. -f1 /proc/uptime; }
	say "=== autodrain: $M min, charger input off (HIZ), ${AWAKE:+wakelocks KEPT (awake baseline)}${AWAKE:-Android may suspend}"; stats; deadman
	put 1 $WD
	g=$(guard_pid)
	input keyevent KEYCODE_SLEEP; sleep 3
	put 1 $CHG/f_en_hiz; sleep 20
	q0=$(cat $GAUGE/charge_now); m0=$(mono); b0=$(boot); s0=$(cat $P/suspend_stats/success)
	alarm_in $((M * 60)); sync
	if [ -z "$AWAKE" ]; then
		[ -n "$g" ] && kill -USR1 $g
		echo cappu-bringup > $P/wake_unlock
	fi
	dd if=/dev/rtc0 of=/dev/null bs=8 count=1 2>/dev/null || say "no blocking read on /dev/rtc0"
	echo cappu-bringup > $P/wake_lock
	[ -n "$g" ] && kill -USR2 $g
	q1=$(cat $GAUGE/charge_now); m1=$(mono); b1=$(boot); s1=$(cat $P/suspend_stats/success)
	put 0 $CHG/f_en_hiz
	input keyevent KEYCODE_WAKEUP
	dt=$((b1 - b0)); [ $dt -gt 0 ] || dt=1
	say "autodrain: $dt s of wall clock, $((dt - (m1 - m0))) s of them asleep in $((s1 - s0)) suspends; charge $q0 -> $q1 uAh; average $(( (q0 - q1) * 36 / dt / 10 )) mA"
	say "autodrain: charger hiz now $(cat $CHG/f_en_hiz) (must be 0)"; stats; active
	;;
*)
	echo "usage: $0 pre | pmtest LEVEL | s2idle SECONDS [GUARD] | auto SECONDS | drain MINUTES [1cpu]"; exit 2
	;;
esac
say "stage $1 finished, waiting for the host"
