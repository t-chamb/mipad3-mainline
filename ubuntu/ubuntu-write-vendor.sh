#!/bin/bash
# ubuntu-write-vendor.sh IMAGE: from Ubuntu on the tablet (root ssh over the USB link), write a
# raw LineageOS 24 vendor image into the los24_vendor volume through LVM, read it back with the
# page cache dropped, and deactivate the volume again. Nothing else is written.
set -euo pipefail
IMG=${1:?raw vendor image}
B=$(dirname "$(readlink -f "$0")")/bench
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3 -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2)
N=$(stat -L -c %s "$IMG"); H=$(sha256sum "$IMG" | cut -d' ' -f1)
# a raw ext4 image: the build's vendor.img is sparse, which would be written and read back
# "correctly" but cannot be mounted (simg2img it first)
[ "$(od -An -tx1 -j1080 -N2 "$IMG" | tr -d ' \n')" = 53ef ] || { echo "$IMG is not a raw ext4 image"; exit 1; }
LV=/dev/cappu/los24_vendor
"${SSH[@]}" "set -e
lvchange -ay cappu/los24_vendor
S=\$(blockdev --getsize64 $LV); [ \"\$S\" -ge $N ] || { echo \"volume \$S bytes < image $N\"; exit 1; }
if findmnt -rn -S $LV >/dev/null; then echo 'los24_vendor is mounted'; exit 1; fi
echo \"los24_vendor active, \$S bytes; before: \$(head -c $N $LV | sha256sum | cut -c1-16)\"" < /dev/null
# gzip: Ubuntu has it on every system (an Essential package); the image has no zstd
gzip -1 -c "$IMG" | "${SSH[@]}" "gzip -dc | dd of=$LV bs=1M conv=fsync status=none"
GOT=$("${SSH[@]}" "sync; echo 3 > /proc/sys/vm/drop_caches; head -c $N $LV | sha256sum | cut -d' ' -f1; lvchange -an cappu/los24_vendor" < /dev/null)
# the same stretch as LineageOS 24 and multiboot-fill.sh see it: volumes.map's offset in the
# lvm partition (los24_vendor 6145 MiB, 1024 MiB)
RAW=$("${SSH[@]}" "[ \"\$(readlink -f /dev/disk/by-partlabel/lvm)\" = /dev/mmcblk0p27 ] || exit 1; dd if=/dev/mmcblk0p27 bs=1048576 skip=6145 count=1024 status=none | head -c $N | sha256sum | cut -d' ' -f1" < /dev/null)
echo "want $H"; echo "lv   $GOT"; echo "raw  $RAW"
[ "$GOT" = "$H" ] && [ "$RAW" = "$H" ] && echo "WRITE-OK los24_vendor $H" || { echo "READBACK MISMATCH"; exit 1; }
