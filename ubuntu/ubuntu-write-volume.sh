#!/bin/bash
# ubuntu-write-volume.sh VOLUME IMAGE: from Ubuntu on the tablet (root ssh over the USB link),
# write a raw LineageOS 24 image into one of its two read-only volumes (los24_system or
# los24_vendor) through LVM, read it back with the page cache dropped, and deactivate the
# volume again. Nothing else is written.
set -euo pipefail
V=${1:?volume: los24_system or los24_vendor}; IMG=${2:?raw image}
# volumes.map: the volume's offset and size in the lvm partition, in MiB, as LineageOS 24 and
# multiboot-fill.sh see it
case $V in
  los24_system) OFF=1; MIB=6144 ;;
  los24_vendor) OFF=6145; MIB=1024 ;;
  *) echo "unknown volume $V"; exit 1 ;;
esac
B=$(dirname "$(readlink -f "$0")")/bench
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3 -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2)
N=$(stat -L -c %s "$IMG"); H=$(sha256sum "$IMG" | cut -d' ' -f1)
# a raw ext4 image: the build's images are sparse, which would be written and read back
# "correctly" but cannot be mounted (simg2img them first)
[ "$(od -An -tx1 -j1080 -N2 "$IMG" | tr -d ' \n')" = 53ef ] || { echo "$IMG is not a raw ext4 image"; exit 1; }
[ "$N" -le $((MIB * 1048576)) ] || { echo "image $N bytes > $V's $MIB MiB"; exit 1; }
LV=/dev/cappu/$V
"${SSH[@]}" "set -e
lvchange -ay cappu/$V
S=\$(blockdev --getsize64 $LV); [ \"\$S\" -ge $N ] || { echo \"volume \$S bytes < image $N\"; exit 1; }
if findmnt -rn -S $LV >/dev/null; then echo '$V is mounted'; exit 1; fi
echo \"$V active, \$S bytes; before: \$(head -c $N $LV | sha256sum | cut -c1-16)\"" < /dev/null
# gzip: Ubuntu has it on every system (an Essential package); the image has no zstd
gzip -1 -c "$IMG" | "${SSH[@]}" "gzip -dc | dd of=$LV bs=1M conv=fsync status=none"
GOT=$("${SSH[@]}" "sync; echo 3 > /proc/sys/vm/drop_caches; head -c $N $LV | sha256sum | cut -d' ' -f1; lvchange -an cappu/$V" < /dev/null)
RAW=$("${SSH[@]}" "[ \"\$(readlink -f /dev/disk/by-partlabel/lvm)\" = /dev/mmcblk0p27 ] || exit 1; dd if=/dev/mmcblk0p27 bs=1048576 skip=$OFF count=$MIB status=none | head -c $N | sha256sum | cut -d' ' -f1" < /dev/null)
echo "want $H"; echo "lv   $GOT"; echo "raw  $RAW"
[ "$GOT" = "$H" ] && [ "$RAW" = "$H" ] && echo "WRITE-OK $V $H" || { echo "READBACK MISMATCH"; exit 1; }
