#!/bin/bash
# Put the LineageOS 24 system and vendor images on the tablet's own storage, as files
# in a directory of the userdata partition next to whatever LineageOS 19.1 keeps
# there, for the standalone boot image (android-boot-local.conf). Runs against a
# tablet that is up on the mainline kernel (the tethered Android, root adb): mounts
# the partition, pushes each image compressed and unpacks it there (sparse), compares
# checksums, unmounts. The data and metadata images are left alone unless
# FRESH=1: the helper creates them empty at the next boot, and Android formats them.
# usage: [FRESH=1] [IMAGES="system vendor"] android-install-local.sh [PRODUCT_OUT]
set -u
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"
P=${1:-/mnt/aosp/lineage-24.0/out/target/product/cappu_ml}
PART=/dev/block/mmcblk0p31; MNT=/mnt/cappu-host; DIR=los24
IMAGES=${IMAGES:-system vendor}
# the build's images are sparse Android images: unpack the ones that are newer
for f in $IMAGES; do
  if [ "$(head -c 4 $P/$f.img | od -An -tx4 | tr -d ' ')" = ed26ff3a ] && [ ! $P/$f.img.raw -nt $P/$f.img ]; then
    simg2img $P/$f.img $P/$f.img.raw
  fi
done
say() { echo "$(date +%T) $*"; }
for f in $IMAGES; do [ -s $P/$f.img.raw ] || { say "missing $P/$f.img.raw (android-host.sh makes it)"; exit 1; }; done
$A shell "mkdir -p $MNT && { grep -q ' $MNT ' /proc/mounts || mount -t ext4 -o noatime $PART $MNT; } && mkdir -p $MNT/$DIR && chmod 700 $MNT/$DIR" || { say "cannot mount $PART"; exit 1; }
trap '$A shell "sync; umount -D $MNT" >/dev/null 2>&1' EXIT
say "mounted: $($A shell "df -h $MNT | tail -1" | tr -s ' ' | cut -d' ' -f2-5)"
# "adb exec-in" would save the temporary file, but its stream goes through a pty on this
# adbd and stops for good at the first byte the terminal takes as flow control.
TMP=${TMPDIR:-/mnt/aosp/tmp/work/scratch}
HELPER=/data/local/tmp/cappu-helper
$A push /mnt/aosp/tmp/work/cappu-init/cappu-helper $HELPER >/dev/null && $A shell "chmod 755 $HELPER" || { say "STOP: cannot put the helper on the tablet"; exit 2; }
for f in $IMAGES; do
  say "compressing $f.img"
  nice -n 10 zstd -3 -T4 -q -f -o $TMP/$f.img.zst $P/$f.img.raw
  say "sending $f.img ($(( $(stat -c %s $TMP/$f.img.zst) >> 20 )) MiB compressed)"
  $A push $TMP/$f.img.zst $MNT/$DIR/$f.img.zst >/dev/null || { say "STOP: push of $f.img.zst failed"; exit 2; }
  $A shell "zstd -d --single-thread -q -f -o $MNT/$DIR/$f.img.new $MNT/$DIR/$f.img.zst && rm -f $MNT/$DIR/$f.img.zst"
  # Android's zstd writes the zeros out: give them back (6 GiB of image, 2 GiB of content)
  $A shell "$HELPER digholes $MNT/$DIR/$f.img.new" | sed 's/^/  /'
  want=$(sha256sum $P/$f.img.raw | cut -d' ' -f1)
  got=$($A shell "sha256sum $MNT/$DIR/$f.img.new" | cut -d' ' -f1)
  [ "$want" = "$got" ] || { say "STOP: $f.img arrived different ($got, expected $want)"; $A shell "rm -f $MNT/$DIR/$f.img.new"; exit 2; }
  $A shell "chmod 600 $MNT/$DIR/$f.img.new && mv -f $MNT/$DIR/$f.img.new $MNT/$DIR/$f.img"
  rm -f $TMP/$f.img.zst
  say "$f.img in place and verified"
done
[ "${FRESH:-0}" = 1 ] && { $A shell "rm -f $MNT/$DIR/userdata.img $MNT/$DIR/metadata.img"; say "old data and metadata images removed"; }
# /metadata has to come formatted: the images built so far do not mark it formattable in
# the fstab, and with an empty one the framework's flag storage is missing and
# system_server dies in a loop ("Invalid feature flag", AdvancedProtectionService).
if ! $A shell "test -s $MNT/$DIR/metadata.img"; then
  truncate -s 64M $TMP/metadata.img && mkfs.ext4 -q -F -b 4096 -L metadata $TMP/metadata.img
  $A push $TMP/metadata.img $MNT/$DIR/metadata.img >/dev/null && $A shell "chmod 600 $MNT/$DIR/metadata.img; $HELPER digholes $MNT/$DIR/metadata.img" | sed 's/^/  /'
  rm -f $TMP/metadata.img
  say "metadata.img created (ext4, 64 MiB)"
fi
$A shell "sync; ls -la $MNT/$DIR | tail -n +2; du -sh $MNT/$DIR; df -h $MNT | tail -1" | sed 's/^/  /'
