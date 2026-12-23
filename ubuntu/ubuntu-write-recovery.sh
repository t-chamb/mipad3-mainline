#!/bin/bash
# ubuntu-write-recovery.sh IMAGE SHA256: from Ubuntu on the tablet (root ssh over the USB link),
# write a boot image into the recovery slot (mmcblk0p8, checked by its partition name), read it
# back with the page cache dropped, and compare. Nothing else is written.
set -euo pipefail
IMG=${1:?boot image}; WANT=${2:?sha256 of the image}
B=$(dirname "$(readlink -f "$0")")/bench
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3 -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2)
H=$(sha256sum "$IMG" | cut -d' ' -f1); N=$(stat -L -c %s "$IMG")
[ "$(head -c 8 "$IMG")" = "ANDROID!" ] || { echo "$IMG is not an Android boot image"; exit 1; }
[ "$H" = "$WANT" ] || { echo "image is $H, not $WANT"; exit 1; }
"${SSH[@]}" "set -e
grep -qx PARTNAME=recovery /sys/class/block/mmcblk0p8/uevent || { echo 'mmcblk0p8 is not recovery'; exit 1; }
S=\$(blockdev --getsize64 /dev/mmcblk0p8); [ \"\$S\" -ge $N ] || { echo \"slot \$S bytes < image $N\"; exit 1; }
echo \"recovery slot \$S bytes; before: \$(head -c $N /dev/mmcblk0p8 | sha256sum | cut -c1-16)\"" < /dev/null
# gzip: Ubuntu has it on every system (an Essential package); the image has no zstd
gzip -1 -c "$IMG" | "${SSH[@]}" "gzip -dc | dd of=/dev/mmcblk0p8 bs=1M conv=fsync status=none"
GOT=$("${SSH[@]}" "sync; echo 3 > /proc/sys/vm/drop_caches; head -c $N /dev/mmcblk0p8 | sha256sum | cut -d' ' -f1" < /dev/null)
echo "want $H"; echo "got  $GOT"
[ "$GOT" = "$H" ] && echo "WRITE-OK recovery $H" || { echo "READBACK MISMATCH"; exit 1; }
