#!/system/bin/sh
# Staged camera bring-up on the tablet (run as root from /data/local/tmp/cam).
#   cam-stage.sh core     media core modules
#   cam-stage.sh seninf   CSI PHY + seninf (MCLK provider, media device)
#   cam-stage.sh rear     S5K3L8: power, MCLK, chip ID over i2c3
#   cam-stage.sh front    S5K5E8
#   cam-stage.sh camsv    capture units; the media graph completes
#   cam-stage.sh cap [args]  capture frames with cam-capture (args passed through)
#   cam-stage.sh status   seninf receiver registers, IRQ counts, clocks, nodes
# Every stage prints the kernel log it produced and stops on a warning or oops.
C=/data/local/tmp/cam
M=$C/mods
mark=$C/.mark

logmark() { dmesg | tail -1 | sed 's/^\[ *\([0-9.]*\)\].*/\1/' > $mark; }
newlog() {
	t=$(cat $mark 2>/dev/null || echo 0)
	dmesg | awk -v t="$t" '{ s=$0; sub(/^\[ */,"",s); sub(/\].*/,"",s); if (s+0 > t+0) print }'
}
check() {
	newlog | tee $C/last.log
	if grep -q -E 'WARNING|BUG|Oops|Call trace|Unable to handle|iommu.*fault|fault.*iommu' $C/last.log; then
		echo "=== STOP: kernel warning or fault, see $C/last.log"
		exit 1
	fi
}
load() {
	for f in "$@"; do
		n=${f##*/}; n=${n#??-}; n=${n%.ko}; n=$(echo $n | tr - _)
		if grep -q "^$n " /proc/modules; then echo "loaded: $n"; continue; fi
		echo "insmod $f"
		insmod $f || { echo "=== insmod $f failed"; check; exit 1; }
	done
}
irqs() { grep -E 'camsv|seninf|15009000|15009800' /proc/interrupts; }

stage=$1
logmark
case "$1" in
core)	load $M/02-* $M/03-* $M/04-* $M/05-* $M/07-* $M/10-* $M/11-* $M/12-* $M/13-* ;;
seninf)	load $M/01-* $M/06-*
	sleep 1
	ls /sys/bus/platform/drivers/mtk-seninf/ 2>/dev/null
	grep -i -E 'mclk|camtg' /sys/kernel/debug/clk/clk_summary ;;
rear)	load $M/08-*; sleep 2
	ls -l /sys/bus/i2c/drivers/s5k3l8/ 2>/dev/null ;;
front)	load $M/09-*; sleep 2
	ls -l /sys/bus/i2c/drivers/s5k5e8/ 2>/dev/null ;;
camsv)	load $M/14-*; sleep 2
	for d in /sys/class/video4linux/*; do echo "$d: $(cat $d/name)"; done
	ls -l /dev/media* /dev/video* /dev/v4l-subdev* 2>/dev/null ;;
cap)	stage=cap; shift; irqs > $C/irq.before
	$C/cam-capture "$@"; rc=$?
	irqs > $C/irq.after
	echo "--- IRQs before/after"; cat $C/irq.before $C/irq.after
	echo "cam-capture exit $rc" ;;
status)	for f in /sys/kernel/debug/*seninf*/status; do echo "== $f"; cat $f; done
	irqs
	grep -i -E 'mclk|camtg|cam_sv|sen_tg|sen_cam' /sys/kernel/debug/clk/clk_summary
	grep -E 'vcama|vgp[123]' /sys/kernel/debug/regulator/regulator_summary 2>/dev/null ;;
*)	sed -n '2,10p' $0; exit 2 ;;
esac
check
echo "=== stage $stage done"
