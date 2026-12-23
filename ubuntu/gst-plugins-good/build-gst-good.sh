#!/bin/bash
# gst-plugins-good for the tablet's Ubuntu 26.04 (arm64): Ubuntu's own source package
# plus the patches in patches/, rebuilt with dpkg-buildpackage in an arm64 chroot under
# qemu-user (binfmt), with a local version suffix (+cappuN), so that apt installs it over
# Ubuntu's build and a later Ubuntu update replaces it.
#
# Why: GStreamer 1.22.6, 1.24 and later crash in v4l2h264enc / v4l2vp8enc on mtk-vcodec-enc
# (patches/0001, the reason is in its header); patches/0002 is the upstream 1.28 branch
# commit that gives multi-plane formats an allocation size (first in 1.28.9); with
# patches/0003 v4l2h264enc keeps the first frame (the driver's stream header in a buffer
# of its own took its place); patches/0004 and 0005 (from Nura, ported to 1.28.2) give the
# decoders' MT21C output caps of its own and register each decoder as a bin with
# v4l2convert (the MDP), so playbin decodes in hardware without a copy.
#
# Every step must succeed. The package's test suite is not run (DEB_BUILD_OPTIONS
# nocheck): under qemu-user it is slow and its timing-sensitive tests are not
# meaningful; the patched plugin is tested on the tablet instead.
#
# usage (root): build-gst-good.sh [all|setup|build|package|shell]
#   package: the binary packages again from a tree the build stage built
#   B       work directory (default /ssd/tmp/gst-build): chroot/ and out/
#   VERSION Ubuntu version that must come out of apt-get source (default below)
#   LOCAL   local suffix (default +cappu5)
set -euo pipefail
W=$(dirname "$(readlink -f "$0")")
B=${B:-/ssd/tmp/gst-build}; C=$B/chroot
TAR=/mnt/aosp/tmp/work/linux/dl/ubuntu-base-26.04.1-base-arm64.tar.gz
SRC=gst-plugins-good1.0
VERSION=${VERSION:-1.28.2-2ubuntu0.7}
LOCAL=${LOCAL:-+cappu5}
J=${JOBS:-20}

say() { echo "== $(date +%T) $*"; }
die() { echo "build-gst-good: $*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || die "run as root"
[ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ] || die "no binfmt handler for aarch64"

up() {
  for d in proc sys dev dev/pts; do mountpoint -q $C/$d || mount --bind /$d $C/$d; done
  rm -f $C/etc/resolv.conf; grep -v '^#' /etc/resolv.conf > $C/etc/resolv.conf
  printf '#!/bin/sh\nexit 101\n' > $C/usr/sbin/policy-rc.d; chmod 755 $C/usr/sbin/policy-rc.d
}
down() {
  set +e
  for d in dev/pts dev sys proc; do mountpoint -q $C/$d && umount $C/$d; done
}
trap down EXIT
cr() {
  chroot $C /usr/bin/env -i HOME=/root TERM=xterm PATH=/usr/sbin:/usr/bin:/sbin:/bin \
    DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 "$@"
}

setup() {
  if [ ! -e $C/etc/os-release ]; then
    say "chroot from $(basename $TAR)"
    grep -q "$(sha256sum < $TAR | cut -d' ' -f1)" $(dirname $TAR)/SHA256SUMS \
      || die "$TAR does not match SHA256SUMS"
    mkdir -p $C; tar -xzf $TAR -C $C --numeric-owner
    # the source package too
    sed -i 's/^Types: deb$/Types: deb deb-src/' $C/etc/apt/sources.list.d/ubuntu.sources
  fi
  up
  say "build dependencies"
  cr apt-get update
  cr apt-get -y install --no-install-recommends build-essential devscripts fakeroot quilt \
    dpkg-dev ca-certificates
  cr apt-get -y build-dep $SRC
}

build() {
  up
  rm -rf $C/build; mkdir -p $C/build
  say "source of $SRC"
  # apt downloads and checks the files against the signed Sources index; they are
  # unpacked with the host's dpkg-source, which is what apt-get source runs itself
  # (dpkg-source --no-check -x). Not in the chroot: Ubuntu 26.04's tar extracts with
  # openat2(), which qemu-user 8.2 does not implement (ENOSYS for every file).
  cr sh -c "cd /build && apt-get source --only-source --download-only $SRC"
  DSC=$(cd $C/build && ls ${SRC}_*.dsc | head -1)
  [ -n "$DSC" ] || die "no .dsc downloaded"
  (cd $C/build && dpkg-source --no-check -x "$DSC" >/dev/null)
  D=$(cd $C/build && ls -d $SRC-*/ | head -1); D=${D%/}
  [ -n "$D" ] || die "no source directory"
  GOT=$(cr dpkg-parsechangelog -l /build/$D/debian/changelog -S Version)
  [ "$GOT" = "$VERSION" ] || die "apt-get source gave $GOT, expected $VERSION (set VERSION to build that one)"
  say "patches"
  for p in $W/patches/*.patch; do
    n=cappu-$(basename $p)
    cp $p $C/build/$D/debian/patches/$n
    echo $n >> $C/build/$D/debian/patches/series
  done
  cr sh -c "cd /build/$D && QUILT_PATCHES=debian/patches quilt push -a -q && QUILT_PATCHES=debian/patches quilt pop -a -q && rm -rf .pc"
  cr sh -c "cd /build/$D && DEBFULLNAME='local build' DEBEMAIL=root@localhost \
    dch -v $(printf %q "$VERSION$LOCAL") --distribution resolute --force-distribution \
    'V4L2 encoders on mtk-vcodec-enc: size each plane memory at the plane size, the upstream 1.28 fix for the multi-plane allocation size, and the stream header joined with the first frame; MT21C decoder output through the MDP (v4l2convert) without a copy.'"
  NEW=$(cr dpkg-parsechangelog -l /build/$D/debian/changelog -S Version)
  [ "$NEW" = "$VERSION$LOCAL" ] || die "version came out as $NEW, expected $VERSION$LOCAL"
  # what dpkg-buildpackage -B -uc -us runs, in its order; the binary step is package()
  say "build $NEW (-j$J)"
  cr sh -c "cd /build/$D && dpkg-checkbuilddeps && dpkg-source --before-build . \
    && DEB_BUILD_OPTIONS='nocheck parallel=$J' debian/rules clean \
    && DEB_BUILD_OPTIONS='nocheck parallel=$J' debian/rules build-arch"
  package
}

# The binary packages of the built tree, then the .buildinfo and .changes. One step does
# not run in the chroot: dh_builddeb, whose dpkg-deb runs GNU tar, and Ubuntu 26.04's tar
# opens every file with openat2(), which qemu-user 8.2 does not implement (every file
# "Cannot stat: Function not implemented", truncated .debs). In the chroot a dh_builddeb
# first in PATH only writes down its arguments; once binary-arch is through, the host's
# own dh_builddeb runs with them, for arm64 (DEB_HOST_ARCH), in the same directory. The
# host's dpkg and debhelper are checked to be the chroot's versions.
package() {
  up
  D=$(cd $C/build && ls -d $SRC-*/ | head -1); D=${D%/}
  [ -n "$D" ] || die "no source directory: run the build stage"
  local p hv cv args
  for p in dpkg debhelper; do
    hv=$(dpkg-query -W -f '${Version}' $p 2>/dev/null || true)
    cv=$(cr dpkg-query -W -f '${Version}' $p 2>/dev/null || true)
    [ -n "$hv" ] && [ "$hv" = "$cv" ] || die "host $p '$hv', chroot $p '$cv': not the same version"
  done
  mkdir -p $C/build/.wrap
  printf '#!/bin/sh\n# runs on the host (build-gst-good.sh, package)\nprintf "%%s\\n" "$*" >> /build/builddeb.args\n' \
    > $C/build/.wrap/dh_builddeb
  chmod 755 $C/build/.wrap/dh_builddeb
  rm -f $C/build/builddeb.args $C/build/builddeb.cmds $C/build/*.deb $C/build/*.ddeb \
    $C/build/*.buildinfo $C/build/*.changes
  rm -rf $C/build/$D/debian/.debhelper/scratch-space
  say "binary-arch (dh_builddeb on the host, debhelper $hv)"
  cr sh -c "cd /build/$D && PATH=/build/.wrap:\$PATH DEB_BUILD_OPTIONS='nocheck parallel=$J' debian/rules binary-arch"
  [ "$(grep -c . $C/build/builddeb.args 2>/dev/null)" = 1 ] || die "dh_builddeb was not called once"
  args=$(cat $C/build/builddeb.args)
  case "$args" in *[!-a-zA-Z0-9=_.\ ]*) die "unexpected dh_builddeb arguments: $args";; esac
  (cd $C/build/$D && env DEB_HOST_ARCH=arm64 DEB_BUILD_OPTIONS="nocheck parallel=$J" \
     dh_builddeb $args) || die "dh_builddeb $args failed"
  for f in $C/build/*.deb $C/build/*.ddeb; do dpkg-deb -c "$f" >/dev/null || die "bad $f"; done
  NEW=$(cr dpkg-parsechangelog -l /build/$D/debian/changelog -S Version)
  cr sh -c "cd /build/$D && dpkg-genbuildinfo --build=any \
    && dpkg-genchanges --build=any -O../${SRC}_${NEW}_arm64.changes \
    && dpkg-source --after-build ."
  mkdir -p $B/out; rm -f $B/out/*
  cp $C/build/*.deb $C/build/*.ddeb $C/build/*.buildinfo $C/build/*.changes $B/out/
  cp $W/patches/*.patch $B/out/
  (cd $B/out && sha256sum *.deb > SHA256SUMS)
  say "packages in $B/out"; ls -la $B/out
}

case "${1:-all}" in
  all) setup; build ;;
  setup) setup ;;
  build) build ;;
  package) package ;;
  shell) up; cr bash ;;
  *) die "unknown stage $1" ;;
esac
