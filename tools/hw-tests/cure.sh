#!/system/bin/sh
# Runs on the tablet (root) against a deaf USB controller: one attempt to revive it per
# call, weakest first, to find out which state is stuck. Writes registers of the USB
# controller and its PHY; the USB link is already dead when this is used, and adb comes
# in over Wi-Fi. usage: cure.sh status|softconn|session|cmp|pdn|suspendm|susfs|fsterm|macrst|dis|role
U=/sys/class/udc/11271000.usb
irq() { grep 'MT_SYSIRQ    64' /proc/interrupts | awk '{print $2}'; }
rd() { devmem $1 4; }
wr() { devmem $1 4 $2; }
st() { echo "  $1: opstate $(rd 0x11273460) pm $(rd 0x11273404) devctl $(rd 0x1127340c) u2ctrl $(rd 0x11280750) sts1 $(rd 0x11280710) sts2 $(rd 0x11280714) dmon1 $(rd 0x11290874) udc $(cat $U/state)"; }
softconn() { echo disconnect > $U/soft_connect; sleep 0.5; echo connect > $U/soft_connect; }
csr() { wr 0x11273404 $(( $(rd 0x11273404) | 0x420 )); wr 0x11273418 7; }
st before; a=$(irq)
case "$1" in
status) ;;
softconn) softconn ;;
session) v=$(rd 0x1127340c); wr 0x1127340c $((v & ~1)); sleep 0.2; st "session cleared"; wr 0x1127340c $((v | 1)) ;;
cmp) v=$(rd 0x11290818); wr 0x11290818 $((v & ~0x100000)); sleep 1; st "comparator off"; wr 0x11290818 $v ;;
pdn) wr 0x11280750 0xca; sleep 0.2; st "port powered down"; wr 0x11280750 0xc8; sleep 0.1; softconn ;;
# Nothing of the controller may be read while its MAC is held in reset or the port is
# disabled: on 2026-11-26 a read at that moment hung the whole system.
macrst) wr 0x11280750 0xd8; wr 0x11280750 0xc8; sleep 0.2; st "MAC reset pulsed"; csr; softconn ;;
dis) wr 0x11280750 0xc9; wr 0x11280750 0xc8; sleep 0.2; st "port disable pulsed"; csr; softconn ;;
# the PHY's own full-speed pull-up, forced past the MAC for a moment (U2PHYDTM0: FORCE_TERMSEL
# and FORCE_XCVRSEL with RG_TERMSEL = 1, RG_XCVRSEL = 01): does the host connect, and does the
# MAC then see its reset?
# the PHY kept out of suspend whatever the MAC says (U2PHYDTM0 FORCE_SUSPENDM with RG_SUSPENDM = 1)
suspendm) v=$(rd 0x11290868); wr 0x11290868 $(( v | 0x40000 | 0x8 )); sleep 1.5; st "PHY suspendm forced high"; wr 0x11290868 $v ;;
# both: PHY awake and its full-speed pull-up forced
susfs) v=$(rd 0x11290868); wr 0x11290868 $(( (v & ~0x34) | 0xe0000 | 0x1c )); sleep 1.5; st "PHY awake and FS termination forced"; wr 0x11290868 $v ;;
fsterm) v=$(rd 0x11290868); wr 0x11290868 $(( (v & ~0x34) | 0xa0000 | 0x14 )); sleep 1.5; st "FS termination forced"; wr 0x11290868 $v ;;
role) S=/sys/class/usb_role/11271000.usb-role-switch/role; echo host > $S; sleep 2; st "role host"; echo device > $S ;;
*) echo "unknown step"; exit 2 ;;
esac
sleep 4; b=$(irq); st after
[ "$b" != "$a" ] && echo "RESULT $1: REVIVED ($((b-a)) controller interrupts in 4 s)" || echo "RESULT $1: still deaf"
