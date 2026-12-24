#!/bin/bash
# Put a 3.18 kernel build (Image.gz-dtb) into a LineageOS 19.1 boot image for the Mi Pad 3.
# The ramdisk, the command line and every header field come from the image named. Before the
# new image is written, the recipe is proven on the donor itself: packing the donor's own
# kernel and ramdisk again must give the donor byte for byte.
# Never flashes.
# usage: mkboot19.sh KERNEL DONOR.img NEW.img
set -euo pipefail
[ $# -eq 3 ] || { sed -n '2,7p' "$0" >&2; exit 2; }
kernel=$(readlink -f "$1") donor=$(readlink -f "$2") new=$(readlink -f "$3")
[ -s "$kernel" ] || { echo "no kernel at $kernel" >&2; exit 1; }
[ -s "$donor" ] || { echo "no image at $donor" >&2; exit 1; }
[ "$donor" != "$new" ] || { echo "the new image would overwrite the donor" >&2; exit 1; }
MK=/mnt/aosp/lineage-19.1/system/tools/mkbootimg
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

python3 $MK/unpack_bootimg.py --boot_img "$donor" --out "$T/donor" > "$T/donor.txt"
field() { sed -n "s/^$1: //p" "$T/donor.txt"; }
[ "$(field 'boot image header version')" = 0 ] || { echo "donor is not a version 0 image" >&2; exit 1; }
cmdline=$(field 'command line args')
# an os_version word of 0 (the boot slot's image) unpacks as 0.0.0 and 2000-00, which
# mkbootimg does not take back; leaving both out writes the same 0
osv=()
[ "$(field 'os version')" = 0.0.0 ] ||
  osv=(--os_version "$(field 'os version')" --os_patch_level "$(field 'os patch level')")

pack() {  # KERNEL OUT
  python3 $MK/mkbootimg.py \
    --header_version 0 --pagesize "$(field 'page size')" --board "$(field 'product name')" \
    --base 0 --kernel_offset "$(field 'kernel load address')" \
    --ramdisk_offset "$(field 'ramdisk load address')" \
    --second_offset "$(field 'second bootloader load address')" \
    --tags_offset "$(field 'kernel tags load address')" \
    "${osv[@]}" \
    --kernel "$1" --ramdisk "$T/donor/ramdisk" \
    --cmdline "$cmdline" \
    -o "$2"
}

# the proof: the donor's own parts give the donor again (a partition dump may carry
# padding after the image; only zero bytes are accepted there)
pack "$T/donor/kernel" "$T/again.img"
n=$(stat -c %s "$T/again.img")
cmp -n "$n" "$T/again.img" "$donor" || { echo "the recipe does not reproduce the donor" >&2; exit 1; }
[ -z "$(tail -c +$((n + 1)) "$donor" | tr -d '\0' | head -c 1)" ] \
  || { echo "the donor has data after the image (a signature?), not handled" >&2; exit 1; }
echo "ok   recipe reproduces $(basename "$donor") ($n bytes)"

pack "$kernel" "$new"
python3 $MK/unpack_bootimg.py --boot_img "$new" --out "$T/new" > "$T/new.txt"
cmp "$T/donor/ramdisk" "$T/new/ramdisk"
cmp "$kernel" "$T/new/kernel"
diff <(grep -v -E '^kernel[_ ]size' "$T/donor.txt") \
     <(grep -v -E '^kernel[_ ]size' "$T/new.txt") \
  || { echo "header fields differ from the donor's" >&2; exit 1; }
echo "ok   ramdisk and header as in $(basename "$donor"), kernel $(basename "$kernel")"
ls -l "$new"
sha256sum "$new"
