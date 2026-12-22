#!/bin/bash
# arm64 sysroot for cross-building Mesa for the tablet's Ubuntu: ubuntu-base plus the
# -dev packages Mesa needs, installed in a chroot under qemu-user. Run as root.
set -eu
W=/mnt/aosp/tmp/work/linux; S=$W/sysroot
TAR=$W/dl/ubuntu-base-26.04.1-base-arm64.tar.gz
down() { set +e; for d in dev/pts dev sys proc; do mountpoint -q $S/$d && umount $S/$d; done; }
trap down EXIT
[ -e $S/etc/os-release ] || { mkdir -p $S; tar -xzf $TAR -C $S --numeric-owner; }
for d in proc sys dev dev/pts; do mountpoint -q $S/$d || mount --bind /$d $S/$d; done
rm -f $S/etc/resolv.conf; grep -v '^#' /etc/resolv.conf > $S/etc/resolv.conf
cr() { chroot $S /usr/bin/env -i HOME=/root TERM=xterm PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive LC_ALL=C "$@"; }
cr apt-get update
cr apt-get -y --no-install-recommends install libc6-dev libstdc++-15-dev libgcc-15-dev libdrm-dev \
  libwayland-dev libwayland-egl-backend-dev wayland-protocols libexpat1-dev zlib1g-dev libzstd-dev \
  libudev-dev libglvnd-dev libdisplay-info-dev libelf-dev libxml2-dev
cr apt-get clean
# absolute links would point into the host when the tree is used as a sysroot
find $S/usr/lib/aarch64-linux-gnu -maxdepth 1 -type l -lname '/*' | while read -r l; do
  t=$(readlink "$l"); ln -sfn "$(realpath -m --relative-to="$(dirname "$l")" "$S$t")" "$l"
done
chmod -R a+rX $S/usr $S/lib* $S/etc 2>/dev/null || true
echo SYSROOT-DONE
