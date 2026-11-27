#!/system/bin/sh
# Runs on the tablet (root): everything readable about the USB controller, to compare a
# working gadget with a deaf one. Reads only. usage: usb-state.sh TAG
O=/data/local/tmp/usbdiag; mkdir -p $O; F=$O/$1.txt
D=/sys/kernel/debug/usb/11271000.usb
mount -t debugfs debugfs /sys/kernel/debug 2>/dev/null
rd() {	# rd NAME BASE FROM TO   (offsets, 4 a step)
	echo "== raw $1 (base $2)"; o=$(($3)); e=$(($4))
	while [ $o -lt $e ]; do printf "%s+%03x: %s\n" $1 $o "$(devmem $(($2 + o)) 4)"; o=$((o + 4)); done
}
{
echo "== tag $1, $(date +%T), uptime $(cut -d' ' -f1 /proc/uptime), $(uname -v)"
echo "udc state: $(cat /sys/class/udc/11271000.usb/state)  speed: $(cat /sys/class/udc/11271000.usb/current_speed)"
echo "role: $(cat /sys/class/usb_role/11271000.usb-role-switch/role 2>&1)  replug: $(cat /sys/module/mtu3/parameters/resume_replug 2>&1)"
echo "suspends: $(cat /sys/power/suspend_stats/success) ok, $(cat /sys/power/suspend_stats/fail) failed, last failed dev '$(cat /sys/power/suspend_stats/last_failed_dev)'"
grep -E "11271000|xhci" /proc/interrupts
echo "runtime pm: $(cat /sys/devices/platform/soc/11271000.usb/power/runtime_status 2>&1) / xhci $(cat /sys/devices/platform/soc/11271000.usb/11270000.usb/power/runtime_status 2>&1)"
for f in regs/reg-ippc regs/reg-dev regs/reg-csr link-state ep-used; do echo "== debugfs $f"; cat $D/$f; done
rd ippc 0x11280700 0 0x100
rd dev 0x11271000 0 0x100
rd dev 0x11271000 0x100 0x300
rd epctl 0x11271800 0 0x40
rd u2csr 0x11273400 0 0x100
rd tphy-shared 0x11290000 0 0x40
rd tphy-u2p0 0x11290800 0 0x100
echo "== clocks"; grep -E "usb|ssusb|sifslv|ref" /sys/kernel/debug/clk/clk_summary 2>/dev/null | head -12
echo "== charger"; for a in f_vbus_stat f_chg_config f_pg_stat; do echo "$a $(cat /sys/class/power_supply/bq24190-charger/$a 2>&1)"; done
} > $F 2>&1
echo "$F: $(wc -l < $F) lines, udc $(cat /sys/class/udc/11271000.usb/state)"
