#!/bin/bash
# Raw backup of the tablet's userdata partition (LineageOS 19.1's /data, not mounted
# while the mainline kernel runs) to this host: read-only on the tablet, compressed
# there with zstd (most of the partition is free space, and the link does 17 MiB/s;
# --single-thread because the Android build of zstd rejects its own default),
# streamed over adb on the USB network link. The host keeps the compressed stream as
# it arrives and computes the SHA-256 and length of what it decompresses to, to
# compare with the tablet's own SHA-256 of the partition.
# usage: userdata-backup.sh OUTFILE.img.zst
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; OUT=${1:?output file}
DEV=/dev/block/mmcblk0p31
SIZE=$($A shell "blockdev --getsize64 $DEV" | tr -d '\r')
echo "$(date +%T) $DEV: $SIZE bytes"
$A exec-out "dd if=$DEV bs=4194304 2>/dev/null | zstd --single-thread -1 -q -c" \
  | tee "$OUT" \
  | nice -n 10 zstd -dc -q \
  | tee >(sha256sum | cut -d' ' -f1 > "$OUT.sha256") \
  | wc -c > "$OUT.bytes"
sleep 2
echo "$(date +%T) $(cat "$OUT.bytes") bytes after decompression, sha256 $(cat "$OUT.sha256"), stored $(stat -c %s "$OUT") bytes"
[ "$(cat "$OUT.bytes")" = "$SIZE" ] && echo "SIZE-OK" || echo "SIZE-MISMATCH"
