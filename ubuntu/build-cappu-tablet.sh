#!/bin/bash
# Build the cappu-tablet package for Ubuntu on the Mi Pad 3: the boot entries
# (kernel-install onto the volume cappu/boot), the tablet services the boot helper ran
# before (cappu-tablet.service), cappu-boot, and the helper itself, built static from
# tools/cappu-helper.c. The files are those under cappu-tablet/. Never installs.
# usage: [VERSION=V] [HELPER=FILE.c] build-cappu-tablet.sh [OUTDIR]
#   OUTDIR: default /ssd/tmp/cappu-tablet/out
set -euo pipefail
H=$(dirname "$(readlink -f "$0")")
D=$(dirname "$H")
OUT=${1:-/ssd/tmp/cappu-tablet/out}
VERSION=${VERSION:-0.1}
SRC=${HELPER:-$D/tools/cappu-helper.c}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

cp -a "$H/cappu-tablet/root" "$T/pkg"
mkdir -p "$T/pkg/usr/libexec/cappu" "$T/pkg/DEBIAN"
aarch64-linux-gnu-gcc -static -O2 -Wall -Werror -D_GNU_SOURCE \
  -o "$T/pkg/usr/libexec/cappu/cappu-helper" "$SRC"
aarch64-linux-gnu-strip "$T/pkg/usr/libexec/cappu/cappu-helper"
chmod 755 "$T/pkg/usr/sbin/cappu-boot"
cp "$H/cappu-tablet/DEBIAN/"{conffiles,postinst,prerm,postrm} "$T/pkg/DEBIAN/"
size=$(du -sk "$T/pkg" | cut -f1)
sed -e "s/@VERSION@/$VERSION/" -e "s/@SIZE@/$size/" "$H/cappu-tablet/DEBIAN/control" \
  > "$T/pkg/DEBIAN/control"
find "$T/pkg" -exec chmod go-w {} +
mkdir -p "$OUT"
DEB=$OUT/cappu-tablet_${VERSION}_arm64.deb
dpkg-deb --root-owner-group -Zxz --build "$T/pkg" "$DEB" >/dev/null
dpkg-deb --contents "$DEB" | awk '{print $1, $6}'
ls -l "$DEB"
sha256sum "$DEB"
