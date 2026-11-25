#!/bin/bash
# Try one value of a USB PHY register on the tablet and put the old value back whatever
# happens: the restore runs on the tablet itself, from a background job started before
# the write, so a value that kills the link (USBPHYACR6 squelch 15 did, 2026-11-23)
# costs half a minute and not a Power-key hold.
# usage: phy-poke.sh ADDR NEWVALUE [SECONDS] -- TEST COMMAND...
W=/mnt/aosp/tmp/work
ADDR=$1; NEW=$2; shift 2
SECS=30; [ "${1:-}" != -- ] && { SECS=$1; shift; }
shift
sh1() { sudo -n python3 -I -u $W/spike-shell.py --wait 15 --timeout 20 "$@" 2>&1 | grep -a -v -e '^\$' -e 'type=1400'; }
OLD=$(sh1 "devmem $ADDR" | grep -a -o '0x[0-9a-fA-F]*' | tail -1)
[ -n "$OLD" ] || { echo "cannot read $ADDR"; exit 1; }
sh1 "(sleep $SECS; devmem $ADDR 4 $OLD) > /dev/null 2>&1 & devmem $ADDR 4 $NEW; echo now \$(devmem $ADDR)" | tail -1
t=$SECONDS
"$@"
left=$((SECS - (SECONDS - t) + 2)); [ $left -gt 0 ] && sleep $left
echo "restored: $(sh1 "devmem $ADDR" | tail -1) (was $OLD)"
