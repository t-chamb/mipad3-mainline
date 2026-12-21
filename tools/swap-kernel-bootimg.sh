#!/bin/bash
# Put another kernel build into an existing boot image. The kernel and the device tree come
# from a build directory, packed and checked against LK's rules by mkspike-bootimg.sh; the
# ramdisk, the command line and the header fields are those of the image named: a new
# kernel under a ramdisk that is not rebuilt. NEW.img is written only once every check
# has passed. Never flashes.
# usage: [S=TREE] [O=BUILDDIR] [DTS=FILE] swap-kernel-bootimg.sh DONOR.img NEW.img
#   S, O, DTS: as for mkspike-bootimg.sh (source tree, build directory, board file)
set -euo pipefail
[ $# -eq 2 ] || { sed -n '2,8p' "$0" >&2; exit 2; }
donor=$(readlink -f "$1") new=$(readlink -f "$2")
[ -s "$donor" ] || { echo "no image at $donor" >&2; exit 1; }
[ "$donor" != "$new" ] || { echo "the new image would overwrite the donor" >&2; exit 1; }
B=$(dirname "$(readlink -f "$0")")
MK=/mnt/aosp/lineage-19.1/system/tools/mkbootimg
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

# kernel + DTB, with the checks; the spike image it also packs is not used
OUT=$T/k "$B/mkspike-bootimg.sh" > "$T/mkspike.log" 2>&1 || { cat "$T/mkspike.log" >&2; exit 1; }
grep -E '^(ok|FAIL) ' "$T/mkspike.log"

python3 $MK/unpack_bootimg.py --boot_img "$donor" --out "$T/donor" > "$T/donor.txt"
field() { sed -n "s/^$1: //p" "$T/donor.txt"; }
[ "$(field 'boot image header version')" = 0 ] || { echo "donor is not a version 0 image" >&2; exit 1; }
cmdline=$(field 'command line args')
[ -z "$(field 'additional command line args')" ] || { echo "donor has an extra command line, not handled" >&2; exit 1; }
# os version and patch level as the donor has them (mkbootimg's defaults are 0.0.0, 2000-00)
ver=(--os_version "$(field 'os version')")
ospl=$(field 'os patch level'); [ "$ospl" = 2000-00 ] || ver+=(--os_patch_level "$ospl")

python3 $MK/mkbootimg.py \
  --header_version 0 --pagesize "$(field 'page size')" --board "$(field 'product name')" \
  --base 0 --kernel_offset "$(field 'kernel load address')" \
  --ramdisk_offset "$(field 'ramdisk load address')" \
  --second_offset "$(field 'second bootloader load address')" \
  --tags_offset "$(field 'kernel tags load address')" \
  --kernel "$T/k/Image.gz-dtb" --ramdisk "$T/donor/ramdisk" \
  --cmdline "$cmdline" "${ver[@]}" \
  -o "$T/new.img"

# read the result back: same ramdisk and header as the donor, the new kernel
python3 $MK/unpack_bootimg.py --boot_img "$T/new.img" --out "$T/new" > "$T/new.txt"
cmp "$T/donor/ramdisk" "$T/new/ramdisk"
cmp "$T/k/Image.gz-dtb" "$T/new/kernel"
diff <(grep -v -E '^kernel[_ ]size' "$T/donor.txt") \
     <(grep -v -E '^kernel[_ ]size' "$T/new.txt") \
  || { echo "header fields differ from the donor's" >&2; exit 1; }
cp "$T/new.img" "$new"
echo "ramdisk and header as in $(basename "$donor"), kernel from ${O:-/mnt/aosp/mainline/build-cappu}"
ls -l "$new"
sha256sum "$new"
