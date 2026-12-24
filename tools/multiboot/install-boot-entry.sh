#!/bin/bash
# Put a boot entry for the boot menu onto the volume cappu/boot, through the tablet's
# running Ubuntu (which mounts it at /boot) over the USB network link: the kernel and
# the initrd go to /boot/ID/, the entry (the Boot Loader Specification's type #1) to
# /boot/loader/entries/ID.conf. Every file is written under another name, checked
# against its SHA-256 and only then renamed into place, the entry last. Ubuntu's own
# kernels do not need this (kernel-install writes their entries); LineageOS 24's does:
#   install-boot-entry.sh los24 "LineageOS 24" lineageos \
#     /ssd/tmp/build-target/arch/arm64/boot/Image /ssd/tmp/cappu-loader/los24-initrd.img \
#     "$(sed -n 's/^CONFIG_CMDLINE="\(.*\)"$/\1/p' /ssd/tmp/build-target/.config)"
# usage: install-boot-entry.sh ID TITLE SORT-KEY KERNEL INITRD OPTIONS
#   KERNEL: an arm64 Image, or one compressed with gzip; VERSION=V sets the entry's
#   version line (default: the version in the kernel image)
set -euo pipefail
[ $# -eq 6 ] || { sed -n '2,14p' "$0" >&2; exit 2; }
id=$1 title=$2 sortkey=$3 kernel=$4 initrd=$5 options=$6
case "$id" in *[!A-Za-z0-9._-]*|'') echo "ID: letters, digits, . _ - only" >&2; exit 2 ;; esac
B=/mnt/aosp/tmp/work/linux/bench
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3
     -o HostKeyAlias=mipad3-ubuntu root@${TABLET:-10.77.0.2})
ver=${VERSION:-$( (gzip -dc "$kernel" 2>/dev/null || cat "$kernel") |
                  strings | sed -n 's/^Linux version \([^ ]*\) .*/\1/p' | head -1)}

"${SSH[@]}" "mountpoint -q /boot && mkdir -p /boot/$id /boot/loader/entries" </dev/null ||
  { echo "the tablet's /boot (cappu/boot) is not mounted" >&2; exit 1; }
put() {	# put LOCAL REMOTE
  local sum; sum=$(sha256sum "$1" | cut -d' ' -f1)
  "${SSH[@]}" "cat > '$2.new' && echo '$sum  $2.new' | sha256sum -c --quiet && sync -f '$2.new' && mv '$2.new' '$2'" < "$1"
  echo "$2: $(stat -c %s "$1") bytes, sha256 $sum"
}
put "$kernel" "/boot/$id/linux"
put "$initrd" "/boot/$id/initrd"
T=$(mktemp)
trap 'rm -f "$T"' EXIT
cat > "$T" <<EOF
# Boot Loader Specification type #1 entry, by tools/multiboot/install-boot-entry.sh
title    $title
version  $ver
sort-key $sortkey
linux    /$id/linux
initrd   /$id/initrd
options  $options
EOF
put "$T" "/boot/loader/entries/$id.conf"
"${SSH[@]}" "sync -f /boot/loader/entries/$id.conf; /usr/libexec/cappu/cappu-helper entries /boot" </dev/null
