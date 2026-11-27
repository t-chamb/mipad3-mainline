#!/system/bin/sh
# Runs on the tablet (root), detached: samples the USB controller as fast as it can and
# writes a line whenever something changed, so that the short moments awake between
# system sleeps are covered (the script is frozen with everything else while asleep).
# Columns: uptime (runs through a sleep), controller interrupt count, USB20_OPSTATE,
# POWER_MANAGEMENT, DEVICE_CONF, SSUSB_IP_PW_STS1, STS2, T-PHY U2PHYDTM1, suspends done.
# Reads only. Stops when /data/local/tmp/usbdiag/watch-stop exists.
O=/data/local/tmp/usbdiag; rm -f $O/watch-stop
exec >$O/watch.log 2>&1
last=""
while [ ! -e $O/watch-stop ]; do
	q=$(grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}')
	s="$(devmem 0x11273460 4) $(devmem 0x11273404 4) $(devmem 0x11273400 4) $(devmem 0x11280710 4) $(devmem 0x11280714 4) $(devmem 0x1129086c 4)"
	n=$(cat /sys/power/suspend_stats/success)
	[ "$s $n" != "$last" ] && { echo "$(cut -d' ' -f1 /proc/uptime) irq $q  $s  n=$n"; last="$s $n"; }
done
