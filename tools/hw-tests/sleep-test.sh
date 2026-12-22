#!/bin/bash
# Host side of the staged sleep tests for the Mi Pad 3 (LineageOS 24, mainline kernel).
# Written from the sources before the first run, so every expectation below is a
# prediction; what happened is in docs/bring-up-log.md ("The rest of the hardware",
# Sleep, for 0 to E; "Deep sleep" for F to I).
#
#   sleep-test.sh STAGE [ARGS]      one stage; prints RESULT: PASS | FAIL | RESET | LOST
#
# The cable stays in for every stage except C (the only one that needs a person).
# Run the stages in this order and stop at the first one that is not PASS.
#
# 0  pre              No sleep. State report, and an RTC alarm 5 s ahead with the tablet
#                     awake: the counts of mt6397-rtc and mt6397-pmic in /proc/interrupts
#                     must go up by one. That alarm is the only wake-up source the later
#                     stages can use without a person, so nothing sleeps before this passes.
#                     Link: untouched.
# A1 pmtest freezer   pm_test=freezer, "echo freeze > /sys/power/state": tasks are frozen,
#                     the kernel waits 5 s and thaws them. Expect rc 0, "PM: suspend entry
#                     (s2idle)" and "suspend debug: Waiting for 5 second(s)". Link: stays up
#                     (adbd is frozen for 5 s). Failure: rc 16 with "Freezing ... failed"
#                     and the task's name in dmesg; the tablet stays up.
# A2 pmtest devices   Every driver's suspend and resume callbacks, no sleep. Expect rc 0.
#                     Link: DROPS for about 6 s (mtu3 takes the pull-up off D+ in its
#                     suspend callback) and re-enumerates. Failures: rc != 0 with the
#                     driver in suspend_stats/last_failed_dev (without the mtu3 fix it is
#                     11271000.usb, errno -16, "ip sleep failed!!!"); a callback that hangs
#                     ends in a DPM watchdog panic after 20 s or the hardware watchdog after
#                     30 s, both a restart into LineageOS 24 with the log in pstore.
# A3 pmtest platform  The same plus the late and noirq phases (power domains off and on, the
#                     EINT wake mask, i2c adapters suspended). Expect rc 0. Link: as A2.
#                     ("processors" and "core" are refused for suspend-to-idle,
#                     kernel/power/suspend.c:587; they belong to deep sleep.)
# B  s2idle 10        A real suspend-to-idle, RTC alarm 10 s ahead, watchdog NOT stopped
#                     (suspend_guard 2): a sleep that does not end is reset after 30 s.
#                     Expect rc 0 after 10..12 s, pm_wakeup_irq = the mt6397-pmic interrupt,
#                     suspend_stats/success one higher. Link: drops for the sleep, back
#                     about 3 s after the wake. Repeat (B 10, 20 times) before going on.
# C  (person)         "sleep-test.sh s2idle 15" and press Power within 15 s, then the same
#                     with a volume key and with the cover: pm_wakeup_irq names the key's
#                     interrupt, and the write returns before the alarm. No risk beyond B.
# D  auto 90          Android suspends by itself: screen off, "cappu-bringup" released for
#                     90 s, watchdog in its normal mode (suspend_guard 1: stopped only while
#                     asleep). Expect one or more successful suspends in the window and the
#                     lock back at the end. Link: down for most of the window.
# E  drain 10 [1cpu]  Ten minutes asleep with the charger's input switched off (HIZ), drain
#                     from the gauge's charge counter; with "1cpu" the five other cores are
#                     taken offline first (their power domains go off), to see what that is
#                     worth. Link: down for the ten minutes. The longest unguarded sleep.
#
# Deep sleep (kernels with mtk-spm-suspend; /sys/power/mem_sleep lists "deep"). Each stage
# selects deep for its one sleep and puts back the mode that was set before.
# F1 deeptest platform    as A3 with "mem" in place of "freeze". Link: as A2.
# F2 deeptest processors  the same plus the secondary CPUs offline and back.
# F3 deeptest core        the same plus the syscore callbacks; all but the sleep itself.
# G  deep 10              a real deep sleep, RTC alarm 10 s ahead, watchdog NOT stopped
#                         (guard 2). Expect rc 0 after 10..12 s and the driver's "woke by"
#                         line in the log. Link: drops for the sleep.
# H  deepdrain 10         as E in deep sleep.
# I  autodrain 20 [awake|deep|s2idle]  Android's own suspends for 20 minutes with the
#                         charger's input off: average current and the time spent suspended.
#                         Without a mode, the kernel's default. Link: down for most of it.
#
# RESET means the tablet restarted during the stage (boot_id changed): the kernel log of
# the failed attempt is then in /sys/fs/pstore, saved next to the stage's log.
# LOST means nothing answered in time: wait for the tablet's own dead-man (150 s of awake
# time, then it restarts itself) and for the watchdog; only after that is it a case for
# the Power key.
#
# ADB_ADDR: the adb device (default 10.77.0.2:5555). OUT: where the logs go (default runs/
# beside this script). LINKUP: tools/link-up.sh; the default is its path on the machine
# this was written on.
set -u
N=${ADB_ADDR:-10.77.0.2:5555}; A="adb -s $N"
HERE=$(cd "$(dirname "$0")" && pwd)
LINKUP=${LINKUP:-/mnt/aosp/mainline/mipad3-dts/tools/link-up.sh}
T=/data/local/tmp
OUT=${OUT:-$HERE/runs}; mkdir -p "$OUT"
say() { echo "$(date +%T) $*"; }
[ $# -ge 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 2; }
stage=$1; shift

alive() { timeout 8 $A shell true >/dev/null 2>&1; }
# the link is gone and back after every stage that suspends devices: address, then adb
back() {	# back SECONDS
	local t0=$SECONDS
	while [ $((SECONDS - t0)) -lt "$1" ]; do
		alive && return 0
		ip -4 addr | grep -q "10.77.0.1/" || "$LINKUP" >/dev/null 2>&1
		timeout 8 adb connect "$N" >/dev/null 2>&1
		sleep 2
	done
	return 1
}

alive || back 30 || { echo "RESULT: LOST (the tablet does not answer on $N before the stage)"; exit 3; }
[ "$($A shell id -u | tr -d '\r')" = 0 ] || { echo "adb is not root: run 'adb -s $N root' first"; exit 1; }
boot0=$($A shell cat /proc/sys/kernel/random/boot_id | tr -d '\r')
run=$OUT/$(date +%Y%m%d-%H%M%S)-$stage; mkdir -p "$run"
$A push "$HERE/sleep-ontablet.sh" $T/sleep-ontablet.sh >/dev/null || exit 1
$A shell "rm -f $T/sleep-test.log"

case "$stage" in
pre)     wait=40 ;;
pmtest)  wait=90 ;;
s2idle)  wait=$(( ${1:-10} + 120 )) ;;
deeptest) wait=90 ;;
deep)    wait=$(( ${1:-10} + 120 )) ;;
deepdrain) wait=$(( ${1:-10} * 60 + 180 )) ;;
auto)    wait=$(( ${1:-60} + 150 )) ;;
drain)   wait=$(( ${1:-10} * 60 + 180 )) ;;
autodrain) wait=$(( ${1:-15} * 60 + 240 )) ;;
*) echo "unknown stage $stage"; exit 2 ;;
esac

say "stage $stage $*: started on the tablet, waiting up to $wait s"
# detached: the stage must go on when adbd's connection dies with the link
$A shell "nohup sh $T/sleep-ontablet.sh $stage $* </dev/null >/dev/null 2>&1 &" >/dev/null 2>&1
sleep 3

t0=$SECONDS; done=0
while [ $((SECONDS - t0)) -lt $wait ]; do
	if back 10; then
		tok=$($A shell "grep -o 'token [0-9]*' $T/sleep-test.log 2>/dev/null | tail -1" | tr -d '\r' | cut -d' ' -f2)
		[ -n "$tok" ] && $A shell "touch $T/sleep-host-ok.$tok" >/dev/null 2>&1
		$A shell "grep -q 'stage $stage finished' $T/sleep-test.log 2>/dev/null" && { done=1; break; }
		$A shell "grep -q 'stage $stage refused' $T/sleep-test.log 2>/dev/null" && { done=2; break; }
		[ "$($A shell cat /proc/sys/kernel/random/boot_id | tr -d '\r')" != "$boot0" ] && break
	fi
	sleep 2
done

if ! alive && ! back 200; then
	echo "RESULT: LOST after $((SECONDS - t0)) s (no answer on $N; see the top of this script)"; exit 3
fi
$A shell "cat $T/sleep-test.log" > "$run/tablet.log" 2>/dev/null
$A shell "dmesg" > "$run/dmesg.txt" 2>/dev/null
boot1=$($A shell cat /proc/sys/kernel/random/boot_id | tr -d '\r')
if [ "$boot1" != "$boot0" ]; then
	$A shell 'for f in /sys/fs/pstore/*; do echo "==== $f"; cat $f; done' > "$run/pstore-of-the-failed-boot.txt" 2>/dev/null
	say "the tablet restarted during the stage; what it logged before:"
	grep -a -E "PM: |watchdog|Unrecoverable|unrecoverable|panic|DEADMAN|ip sleep" "$run/pstore-of-the-failed-boot.txt" | tail -15
	echo "RESULT: RESET (logs in $run)"; exit 4
fi
cat "$run/tablet.log"
[ $done = 2 ] && { echo "RESULT: FAIL (the tablet refused the stage, see its log; logs in $run)"; exit 5; }
if [ $done != 1 ]; then echo "RESULT: FAIL (the stage did not finish in $wait s; logs in $run)"; exit 5; fi
case "$stage" in
pre)	# both counters one higher in the second listing
	awk '/irq mt6397-rtc count/ {r[++n]=$NF} /irq mt6397-pmic count/ {p[++m]=$NF} END {exit !(n==2 && m==2 && r[2]>r[1] && p[2]>p[1])}' "$run/tablet.log" \
		&& echo "RESULT: PASS (the RTC alarm interrupt arrives)" || { echo "RESULT: FAIL (no RTC alarm interrupt: do not go on to stage B)"; exit 5; } ;;
pmtest|s2idle|deeptest|deep)
	grep -q "write returned 0" "$run/tablet.log" && echo "RESULT: PASS (logs in $run)" || { echo "RESULT: FAIL (see last_failed_dev above; logs in $run)"; exit 5; } ;;
auto)
	grep -q "auto: [1-9][0-9]* successful suspends" "$run/tablet.log" && echo "RESULT: PASS (logs in $run)" || { echo "RESULT: FAIL (Android did not suspend: see the active wakeup sources above)"; exit 5; } ;;
autodrain)
	grep -q "charger hiz now 0" "$run/tablet.log" && echo "RESULT: PASS (logs in $run)" || { echo "RESULT: FAIL (logs in $run; check f_en_hiz)"; exit 5; } ;;
drain|deepdrain)
	grep -q "write returned 0" "$run/tablet.log" && grep -q "charger hiz now 0" "$run/tablet.log" && echo "RESULT: PASS (logs in $run)" || { echo "RESULT: FAIL (logs in $run; check f_en_hiz)"; exit 5; } ;;
esac
