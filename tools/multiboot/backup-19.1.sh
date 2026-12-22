#!/bin/bash
# Raw backup of the tablet's userdata partition, taken from LineageOS 19.1 over adb
# (root) before the multi-boot conversion. The partition holds everything that the
# conversion touches: 19.1's own data and the LineageOS 24 image files in /data/los24.
# The framework is stopped for the copy so that next to nothing writes meanwhile; the
# image is then what the file system looks like after a power cut, which ext4's journal
# is there for. Read-only on the tablet apart from stopping and starting the framework
# (and a fifo and a checksum file in /dev, which is a tmpfs).
#
# The partition comes over in pieces of PIECE MiB, stored CHUNK MiB to a file (zstd
# frames, simply appended). The tablet computes the sha256 of each piece from the same
# read that feeds the compressor; the host decompresses what arrived and compares, and
# fetches the piece again when it differs. That is needed: adb from 19.1 to the host
# over USB hands over a stretch of stale data about once per 50 to 150 MB (2026-12-20:
# 16384 and 12952 bytes, the first a repeat of bytes sent 93 kB earlier; also with no
# other adb command running).
#
# Checked at the end: total length, and every file of /los24 read out of the image
# against the checksum the tablet computes of the same file directly. Those files are
# kept next to the backup (los24-*): the conversion writes them into the volumes.
# usage: [MINBATT=30] [CHUNK=2048] [PIECE=32] [RESUME=1] backup-19.1.sh OUTDIR
# restore: cat userdata-19.1.part-*.zst | zstd -dc > image   (then dd onto the partition)
set -u
OUT=${1:?output directory}; mkdir -p "$OUT"
CHUNK=${CHUNK:-2048}; PIECE=${PIECE:-32}
S=$(adb -P 5037 devices -l | awk '$2=="device" && /device:cappu / {print $1}')
[ -n "$S" ] || { echo "STOP: tablet not on adb"; exit 1; }
A="adb -P 5037 -s $S"; DEV=/dev/block/mmcblk0p31
say() { echo "$(date +%T) $*"; }
[ "$($A shell id -u | tr -d '\r')" = 0 ] || { echo "STOP: adb is not root (adb root)"; exit 1; }
[ "$($A shell getprop ro.build.version.release | tr -d '\r')" = 12 ] || { echo "STOP: this is not LineageOS 19.1"; exit 1; }
B=$($A shell cat /sys/class/power_supply/battery/capacity | tr -d '\r')
[ "$B" -ge "${MINBATT:-30}" ] || { echo "STOP: battery $B %, ${MINBATT:-30} % needed"; exit 1; }
SIZE=$($A shell blockdev --getsize64 $DEV | tr -d '\r')
say "$DEV: $SIZE bytes, battery $B %"

TOTAL=$(( (SIZE + 1048575) / 1048576 )); OFF=0; BAD=0; NP=0
if [ -n "${RESUME:-}" ]; then
  # carry on after an interrupted run: only while the framework is still stopped from
  # that run (same boot), so that the pieces belong to one quiet file system
  [ "$($A shell getprop init.svc.zygote | tr -d '\r')" = stopped ] || { echo "STOP: the framework is running; start over without RESUME"; exit 1; }
  NP=$(wc -l < "$OUT/pieces-raw.sha256"); OFF=$(( NP * PIECE ))
  say "resuming at $OFF MiB ($NP pieces stored)"
else
  FILES=$($A shell 'ls /data/los24' | tr -d '\r')
  say "checksums of /data/los24 on the tablet: $(echo $FILES)"
  : > "$OUT/los24-tablet.sha256"
  for f in $FILES; do
    echo "$($A shell sha256sum /data/los24/$f | cut -d' ' -f1) $f" >> "$OUT/los24-tablet.sha256"
  done
  cat "$OUT/los24-tablet.sha256"
  $A shell 'stop; sleep 8; sync'
  say "framework stopped, copying in pieces of $PIECE MiB, $CHUNK MiB to a file"
  rm -f "$OUT/pieces-raw.sha256" "$OUT"/userdata-19.1.part-*.zst
fi
TMP=$OUT/piece.tmp
while [ $OFF -lt $TOTAL ]; do
  N=$(( OFF / CHUNK ))
  P=$(printf '%s/userdata-19.1.part-%03d.zst' "$OUT" $N)
  WANT=$(( SIZE - OFF * 1048576 )); [ $WANT -gt $(( PIECE * 1048576 )) ] && WANT=$(( PIECE * 1048576 ))
  ok=0
  for try in 1 2 3 4 5 6 7 8; do
    timeout 60 $A wait-for-device
    timeout 300 $A exec-out "rm -f /dev/bk.fifo /dev/bk.sha; mkfifo /dev/bk.fifo; sha256sum < /dev/bk.fifo > /dev/bk.sha & dd if=$DEV bs=1048576 skip=$OFF count=$PIECE 2>/dev/null | tee /dev/bk.fifo | zstd --single-thread -1 -q -c; wait" > "$TMP"
    T=$(timeout 30 $A shell cat /dev/bk.sha | cut -d' ' -f1)
    G=$(zstd -dc -q "$TMP" 2>/dev/null | sha256sum | cut -d' ' -f1)
    LEN=$(zstd -dc -q "$TMP" 2>/dev/null | wc -c)
    if [ ${#T} = 64 ] && [ "$T" = "$G" ] && [ "$LEN" = "$WANT" ]; then ok=1; break; fi
    BAD=$((BAD + 1)); say "offset $OFF MiB try $try differs (tablet ${T:0:16}, host ${G:0:16}, $LEN of $WANT bytes): again"
  done
  [ $ok = 1 ] || { $A shell start; echo "STOP: the piece at $OFF MiB did not arrive intact in 8 tries"; exit 2; }
  cat "$TMP" >> "$P"
  echo "$T  offset-mib=$OFF  bytes=$WANT" >> "$OUT/pieces-raw.sha256"
  NP=$((NP + 1)); OFF=$((OFF + PIECE))
  [ $(( OFF % CHUNK )) = 0 ] && say "$OFF of $TOTAL MiB, $BAD repeats so far"
done
rm -f "$TMP"; N=$(ls "$OUT"/userdata-19.1.part-*.zst | wc -l)
$A shell 'rm -f /dev/bk.fifo /dev/bk.sha; start'
say "framework started again; $NP pieces in $N files, $BAD repeats, battery $($A shell cat /sys/class/power_supply/battery/capacity | tr -d '\r') %"

# every piece had its expected length, so the sum is the partition; conv=sparse can
# leave the file short when the image ends in zeros, hence the truncate
RAW=$OUT/userdata-19.1.img
cat "$OUT"/userdata-19.1.part-*.zst | zstd -dc -q | dd of="$RAW" bs=4M conv=sparse status=none
truncate -s "$SIZE" "$RAW"
say "image assembled; reading the /los24 files out of it"
FAIL=0
while read -r REF f; do
  debugfs -R "dump /los24/$f $OUT/los24-$f" "$RAW" > /dev/null 2>&1
  GOT=$(sha256sum "$OUT/los24-$f" | cut -d' ' -f1)
  if [ ${#REF} = 64 ] && [ "$REF" = "$GOT" ]; then say "  $f identical"; else say "  $f DIFFERS (tablet $REF, image $GOT)"; FAIL=1; fi
done < "$OUT/los24-tablet.sha256"
[ $FAIL = 0 ] || { echo "STOP: a file inside the image differs"; exit 2; }
debugfs -R "ls -l /" "$RAW" 2>/dev/null | head -60 > "$OUT/root-listing.txt"
( cd "$OUT" && sha256sum userdata-19.1.part-*.zst > pieces-zst.sha256 )
rm -f "$RAW"
say "BACKUP-OK $OUT ($N files)"
