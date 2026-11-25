#!/bin/bash
# Boot the spike that is already in the recovery partition N times and record, for each
# boot, whether the display came up (vblanks counted from the shell) or the kernel hung.
# fastboot is used for commands only. The tablet is left in fastboot at the end.
# usage: spike-soak.sh N [LABEL]
set -u
[ -f "$(dirname "$0")/local.env" ] && . "$(dirname "$0")/local.env"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}
export ANDROID_SERIAL=$SER
W=/mnt/aosp/tmp/work
N=${1:-6}; LABEL=${2:-soak}
LOG=$W/soak-$LABEL.log
say() { echo "$(date +%T) $*" | tee -a $LOG; }
sh_spike() { sudo -n python3 -I -u $W/spike-shell.py "$@"; }
gadget() { local d; for d in /dev/ttyACM*; do [ -e "$d" ] || continue; udevadm info -q property -n "$d" 2>/dev/null | grep -qx 'ID_VENDOR_ID=0525' && return 0; done; return 1; }
in_fastboot() { timeout 5 fastboot devices 2>/dev/null | grep -q $SER; }
on_adb() { [ "$(timeout 5 adb get-state 2>/dev/null)" = device ]; }
brief() { sed -E 's/\x1b\[[0-9;]*m//g; s/^\[ *[0-9.]+\] //; s/.*after (probe of|initcall) ([^ ]+).*CG0 ([0-9a-f]+)->([0-9a-f]+).*DSI0.MODE ([0-9a-f]+)->([0-9a-f]+)/\2:\4:\6/; s/mediatek-disp-ovl 1400c000.ovl: //' | tr '\n' ' ' | cut -c1-700; }
wait_for() { local t=$SECONDS; until $2; do [ $((SECONDS-t)) -ge $1 ] && return 1; sleep 2; done; }
to_fastboot() {
  if gadget; then
    sh_spike --wait 5 --timeout 20 '!cappu-helper restart || echo b > /proc/sysrq-trigger' >/dev/null 2>&1
  elif on_adb && ! in_fastboot; then
    adb reboot bootloader
  fi
  wait_for 150 in_fastboot
}
: > $LOG
ok=0; hung=0
for i in $(seq 1 $N); do
  to_fastboot || { say "STOP: tablet did not reach fastboot"; exit 1; }
  timeout 20 fastboot getvar product >/dev/null 2>&1 || { say "STOP: fastboot not answering"; exit 1; }
  timeout 20 fastboot oem reboot-recovery >/dev/null 2>&1
  if ! wait_for 60 gadget; then say "boot $i: NO-GADGET"; hung=$((hung+1)); wait_for 150 in_fastboot; continue; fi
  sleep 8; wait_for 20 gadget
  CMD='cappu-helper vblank 30; dmesg | grep -c "vblank wait timed out"; dmesg | grep -E "cappu-mm: display state changed|taking over|still busy"'
  out=$(sh_spike --wait 20 --timeout 20 "$CMD" 2>&1 | grep -v '^\$' | brief)
  if ! echo "$out" | grep -q 'frames in' && sleep 6 && gadget; then
    # the port can drop once while init re-selects the USB-C role: ask again
    out=$(sh_spike --wait 20 --timeout 20 "$CMD" 2>&1 | grep -v '^\$' | brief)
  fi
  if echo "$out" | grep -q 'frames in'; then ok=$((ok+1)); say "boot $i: OK   $out"
  else hung=$((hung+1)); say "boot $i: HUNG $out"; wait_for 150 in_fastboot; fi
done
to_fastboot
say "RESULT $LABEL: $ok ok, $hung hung of $N"
