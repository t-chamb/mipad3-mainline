#!/system/bin/sh
# Runs on the tablet (root): watches the overlay's frame interrupt count while the
# display is awake and reports the moment it stops advancing (three 2 s samples in a row
# without a new interrupt while the interrupt is enabled and dumpsys power says Awake),
# with the overlay's flow-control state. Exits 1 then, 0 after SECONDS without that.
# The frame interrupt is enabled only while DRM wants vblank events: mediatek-drm's
# mtk_ovl_enable_vblank() sets OVL_FME_CPL_INT (bit 1) in INTEN and
# mtk_ovl_disable_vblank() clears it. A still screen that nothing waits on has it off,
# and the count then stands still by design; those samples do not count.
# usage: ovl-watch.sh SECONDS
irqs() { grep "1400c000" /proc/interrupts | awk '{ print $2 }'; }
wanted() { [ $(( $(devmem 0x1400c004 4) & 2 )) != 0 ]; }
awake() { [ "$(dumpsys power 2>/dev/null | grep -m1 -o 'mWakefulness=[A-Za-z]*')" = mWakefulness=Awake ]; }
end=$(( $(cut -d. -f1 /proc/uptime) + $1 )); bad=0; p=$(irqs)
while [ $(cut -d. -f1 /proc/uptime) -lt $end ]; do
	sleep 2; c=$(irqs)
	if [ "$c" = "$p" ] && wanted && awake; then bad=$((bad + 1)); else bad=0; fi
	p=$c
	if [ $bad -ge 3 ]; then
		echo "overlay interrupts stopped at $c, uptime $(cut -d' ' -f1 /proc/uptime): flow $(devmem 0x1400c240 4) $(devmem 0x1400c240 4) inten $(devmem 0x1400c004 4) en $(devmem 0x1400c00c 4) src_con $(devmem 0x1400c02c 4)"
		exit 1
	fi
done
echo "overlay alive after $1 s ($(irqs) interrupts)"
