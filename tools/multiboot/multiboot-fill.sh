#!/bin/bash
# Write an image into one of the tablet's logical volumes, from LineageOS 19.1 over adb
# (root). 19.1's kernel does not need lvm for this: the volume is a known stretch of
# the "lvm" partition (multiboot-convert.py map), and the image is written there with
# dd. Nothing outside the volume's stretch is written.
#
# The image goes over in pieces of PIECE MiB, because adb over USB with 19.1 hands over
# damaged data now and then (see backup-19.1.sh). For each piece: the tablet says what
# is in that place already (a piece that is there is skipped, which also makes a
# second run cheap); otherwise the piece is pushed compressed, its checksum compared on
# the tablet before anything is unpacked, written, and read back. At the end the whole
# stretch is read back once more with the page cache dropped.
# usage: [PIECE=64] [ADB_PORT=5037] multiboot-fill.sh MAPFILE VOLUME IMAGE      IMAGE: a raw image
# ADB_PORT: the adb server to use. A server that has run for days can stop noticing new
# USB devices; a private one (adb -P 5038 start-server) sees the tablet.
set -u
MAP=${1:?map file}; VOL=${2:?volume}; IMG=${3:?image}; PIECE=${PIECE:-64}; P=${ADB_PORT:-5037}
S=$(adb -P $P devices -l | awk '$2=="device" && /device:cappu / {print $1}')
[ -n "$S" ] || { echo "STOP: tablet not on adb"; exit 1; }
A="adb -P $P -s $S"; PART=/dev/block/mmcblk0p27; TMP=/data/local/tmp/fill.zst
Z=${TMPDIR:-/mnt/aosp/tmp/work/scratch}/fill-$VOL-$$.zst
say() { echo "$(date +%T) $*"; }
# The link also hangs: the transfer stops, and the tablet either drops out of adb's list
# while it is still on the bus or stays listed and answers nothing. Taking the USB
# device away from the host and giving it back (authorized 0, then 1) brings it back;
# needs sudo. So before every use: one small command that must answer.
there() {
  for n in 1 2 3 4 5; do
    [ "$(timeout 8 $A shell echo ok 2>/dev/null | tr -d '\r')" = ok ] && return 0
    for d in /sys/bus/usb/devices/*; do
      [ "$(cat $d/idVendor 2>/dev/null):$(cat $d/idProduct 2>/dev/null)" = 0e8d:201c ] || continue
      say "the tablet does not answer: re-enumerating ${d##*/}" >&2
      echo 0 | sudo -n tee $d/authorized > /dev/null; sleep 3; echo 1 | sudo -n tee $d/authorized > /dev/null
    done
    timeout 30 $A wait-for-device 2>/dev/null; sleep 2
  done
  return 1
}
dev() { there; timeout "$1" $A shell "$2" 2>/dev/null | tr -d '\r'; }
[ "$(dev 20 'id -u')" = 0 ] || { echo "STOP: adb is not root"; exit 1; }
[ "$(dev 20 'getprop ro.build.version.release')" = 12 ] || { echo "STOP: this is not LineageOS 19.1"; exit 1; }
dev 20 'grep -q PARTNAME=lvm /sys/block/mmcblk0/mmcblk0p27/uevent && echo yes' | grep -q yes || { echo "STOP: mmcblk0p27 is not the lvm partition"; exit 1; }
set -- $(grep "^$VOL " "$MAP"); [ $# = 3 ] || { echo "STOP: $VOL is not in $MAP"; exit 1; }
OFF=$2; SIZE=$3
PSIZE=$(dev 20 "blockdev --getsize64 $PART")
[ $(( (OFF + SIZE) << 20 )) -le "$PSIZE" ] || { echo "STOP: the volume would end outside the partition"; exit 1; }
BYTES=$(stat -c %s "$IMG")
[ "$BYTES" -le $(( SIZE << 20 )) ] || { echo "STOP: the image ($BYTES bytes) is larger than $VOL ($SIZE MiB)"; exit 1; }
say "$VOL: $BYTES bytes to MiB $OFF of $PART (volume of $SIZE MiB), pieces of $PIECE MiB"
MIB=$(( (BYTES + 1048575) >> 20 )); I=0; SENT=0; SKIP=0; BAD=0
while [ $I -lt $MIB ]; do
  N=$(( BYTES - (I << 20) )); [ $N -gt $(( PIECE << 20 )) ] && N=$(( PIECE << 20 ))
  H=$(dd if="$IMG" bs=1048576 skip=$I count=$PIECE status=none | sha256sum | cut -d' ' -f1)
  RB="dd if=$PART bs=1048576 skip=$(( OFF + I )) count=$PIECE 2>/dev/null | head -c $N | sha256sum | cut -d' ' -f1"
  if [ "$(dev 60 "$RB")" = "$H" ]; then
    SKIP=$((SKIP + 1))
  else
    ok=0
    for try in 1 2 3 4 5 6 7 8 9 10 11 12; do
      # another compression level on every try: one piece hung the push every time at
      # one particular length (4475330 bytes), and went through at another
      dd if="$IMG" bs=1048576 skip=$I count=$PIECE status=none | zstd -$(( 1 + (try + 1) % 5 )) -q -c > "$Z"
      ZS=$(sha256sum "$Z" | cut -d' ' -f1)
      there
      timeout 60 $A push "$Z" $TMP > /dev/null 2>&1
      G=$(dev 90 "[ \"\$(sha256sum $TMP | cut -d' ' -f1)\" = $ZS ] || { echo badpush; exit; }; zstd -dc -q $TMP | head -c $N | dd of=$PART bs=1048576 seek=$(( OFF + I )) conv=notrunc 2>/dev/null; sync; $RB")
      [ "$G" = "$H" ] && { ok=1; break; }
      BAD=$((BAD + 1)); say "MiB $I try $try: ${G:0:16} (expected ${H:0:16}): again"
    done
    [ $ok = 1 ] || { dev 20 "rm -f $TMP"; rm -f "$Z"; echo "STOP: the piece at MiB $I did not get there in 12 tries"; exit 2; }
    SENT=$((SENT + 1))
  fi
  I=$(( I + PIECE ))
  [ $(( I % 1024 )) = 0 ] && say "$I of $MIB MiB ($SENT written, $SKIP there already, $BAD repeats)"
done
dev 20 "rm -f $TMP"; rm -f "$Z"
say "written ($SENT pieces, $SKIP there already, $BAD repeats); reading the whole volume back"
SUM=$(sha256sum "$IMG" | cut -d' ' -f1)
GOT=$(dev 1800 "sync; echo 3 > /proc/sys/vm/drop_caches; dd if=$PART bs=1048576 skip=$OFF count=$SIZE 2>/dev/null | head -c $BYTES | sha256sum | cut -d' ' -f1")
[ "$GOT" = "$SUM" ] || { echo "STOP: $VOL reads back different ($GOT, expected $SUM)"; exit 2; }
say "FILL-OK $VOL $SUM"
