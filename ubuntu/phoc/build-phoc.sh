#!/bin/bash
# phoc for the tablet's Ubuntu 26.04 (arm64): Ubuntu's own source package plus the patches
# in patches/, rebuilt with dpkg-buildpackage in an arm64 chroot under qemu-user (binfmt),
# with a local version suffix (+cappuN), so that apt installs it over Ubuntu's build. Same
# approach as gst-good/build-gst-good.sh, with one difference: Ubuntu's version here is
# Debian's plain 0.54.0-1, and an Ubuntu stable, security or rebuild update of it
# (0.54.0-1ubuntu0.1, 0.54.0-1ubuntu1, 0.54.0-1build1) sorts below 0.54.0-1+cappu1, so apt
# keeps this build and does not offer that update. Rebuild it here with VERSION set to the
# new version. A new Debian revision or upstream version (0.54.0-2, 0.54.1-1) does sort
# above it and replaces it, without the patch.
#
# Why: phoc 0.54 draws every surface texture with blending on unless its buffer has no
# alpha channel (XRGB). On the GX6250 a blended layer makes the hardware shade everything
# under it, so the full-output clear and the ARGB wallpaper under a maximised client cost
# about 3.5 ms of fragment time per frame (an estimate from bench/fillbench; bench/compbench
# measures it as CWGPH against CuGPH, the same frame with the wallpaper unblended).
# patches/0001 draws a surface without blending when its opaque region covers what is
# drawn, as wlroots' scene graph does (the reason is in its header).
#
# Every step must succeed. phoc's test suite runs between the build and the packages
# unless NOCHECK=1 (see check() for why this script runs it and not debian/rules).
#
# usage (root): build-phoc.sh [all|setup|build|check|package|shell]
#   check:   the test suite again in a tree the build stage built
#   package: the binary packages again from a tree the build stage built
#   B       work directory (default /ssd/tmp/cappu-perf/phoc): chroot/ and out/
#   VERSION Ubuntu version that must come out of apt-get source (default below)
#   LOCAL   local suffix (default +cappu1)
#   NOCHECK 1: do not run the test suite
set -euo pipefail
W=$(dirname "$(readlink -f "$0")")
B=${B:-/ssd/tmp/cappu-perf/phoc}; C=$B/chroot
TAR=/mnt/aosp/tmp/work/linux/dl/ubuntu-base-26.04.1-base-arm64.tar.gz
SRC=phoc
VERSION=${VERSION:-0.54.0-1}
LOCAL=${LOCAL:-+cappu1}
J=${JOBS:-20}
# the changelog entry's author (DEBFULLNAME and DEBEMAIL, as dch takes them)
NAME=${DEBFULLNAME:-local build}
MAIL=${DEBEMAIL:-root@localhost}
if [ "${NOCHECK:-0}" = 1 ]; then OPTS="nocheck parallel=$J"; else OPTS="parallel=$J"; fi

say() { echo "== $(date +%T) $*"; }
die() { echo "build-phoc: $*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || die "run as root"
[ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ] || die "no binfmt handler for aarch64"

# dev/shm gets a tmpfs of its own: the bind of /dev does not carry the host's, and the
# devtmpfs under it holds 4 MiB, so the tests' shared-memory buffers die with SIGBUS.
up() {
  for d in proc sys dev dev/pts; do mountpoint -q $C/$d || mount --bind /$d $C/$d; done
  mountpoint -q $C/dev/shm || mount -t tmpfs -o nosuid,nodev,mode=1777,size=1g shm $C/dev/shm
  rm -f $C/etc/resolv.conf; grep -v '^#' /etc/resolv.conf > $C/etc/resolv.conf
  printf '#!/bin/sh\nexit 101\n' > $C/usr/sbin/policy-rc.d; chmod 755 $C/usr/sbin/policy-rc.d
}
# What the tests start (Xvfb, Xwayland) can still hold /dev for a moment after they end.
down() {
  set +e
  local d n
  for d in dev/shm dev/pts dev sys proc; do
    for n in 1 2 3 4 5 6 7 8 9 10; do
      mountpoint -q $C/$d || break
      umount $C/$d 2>/dev/null && break
      sleep 1
    done
    mountpoint -q $C/$d && echo "build-phoc: $C/$d is still mounted" >&2
  done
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
  cr sh -c "cd /build && apt-get source --only-source --download-only $SRC=$VERSION"
  DSC=$(cd $C/build && ls ${SRC}_*.dsc | head -1)
  [ -n "$DSC" ] || die "no .dsc downloaded"
  (cd $C/build && dpkg-source --no-check -x "$DSC" >/dev/null)
  D=$(cd $C/build && ls -d $SRC-*/ | head -1); D=${D%/}
  [ -n "$D" ] || die "no source directory"
  GOT=$(cr dpkg-parsechangelog -l /build/$D/debian/changelog -S Version)
  [ "$GOT" = "$VERSION" ] || die "apt-get source gave $GOT, expected $VERSION (set VERSION to build that one)"
  say "patches"
  [ -f $C/build/$D/debian/patches/series ] || { mkdir -p $C/build/$D/debian/patches; : > $C/build/$D/debian/patches/series; }
  for p in $W/patches/*.patch; do
    n=cappu-$(basename $p)
    cp $p $C/build/$D/debian/patches/$n
    echo $n >> $C/build/$D/debian/patches/series
  done
  cr sh -c "cd /build/$D && QUILT_PATCHES=debian/patches quilt push -a -q && QUILT_PATCHES=debian/patches quilt pop -a -q && rm -rf .pc"
  cr sh -c "cd /build/$D && DEBFULLNAME=$(printf %q "$NAME") DEBEMAIL=$(printf %q "$MAIL") \
    dch -v $(printf %q "$VERSION$LOCAL") --distribution resolute --force-distribution \
    'Draw a surface without blending where its opaque region covers what is drawn, as wlr_scene does, so that the GPU does not shade what is under an opaque wallpaper.'"
  NEW=$(cr dpkg-parsechangelog -l /build/$D/debian/changelog -S Version)
  [ "$NEW" = "$VERSION$LOCAL" ] || die "version came out as $NEW, expected $VERSION$LOCAL"
  # what dpkg-buildpackage -B -uc -us runs, in its order; the binary step is package()
  say "build $NEW ($OPTS)"
  cr sh -c "cd /build/$D && dpkg-checkbuilddeps && dpkg-source --before-build . \
    && DEB_BUILD_OPTIONS='$OPTS' debian/rules clean \
    && DEB_BUILD_OPTIONS='$OPTS' debian/rules build-arch"
  [ "${NOCHECK:-0}" = 1 ] || check
  package
}

# phoc's test suite. debian/rules has an override_dh_auto_test for it, but its command is
# indented with spaces instead of a tab, so make reads the line as an assignment to LC_ALL
# and the override runs nothing: Ubuntu's build of 0.54.0-1 does not run the tests either.
# Run them here as that line means to, in dh's build directory: tests/meson.build sets the
# X11 backend (on Xvfb) and the pixman renderer. Everything runs under qemu-user, hence the
# longer timeouts. The screenshot tests draw XRGB clients, whose opaque region is the whole
# surface, so they go through the unblended path of patches/0001.
check() {
  up
  D=$(cd $C/build && ls -d $SRC-*/ | head -1); D=${D%/}
  [ -n "$D" ] || die "no source directory: run the build stage"
  BD=obj-aarch64-linux-gnu
  [ -f $C/build/$D/$BD/build.ninja ] || die "no $BD in /build/$D: run the build stage"
  say "test suite"
  cr sh -c "cd /build/$D && xvfb-run -a -s '-screen 0 1024x768x24' \
    meson test -C $BD --print-errorlogs --num-processes 4 --timeout-multiplier 10"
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
  printf '#!/bin/sh\n# runs on the host (build-phoc.sh, package)\nprintf "%%s\\n" "$*" >> /build/builddeb.args\n' \
    > $C/build/.wrap/dh_builddeb
  chmod 755 $C/build/.wrap/dh_builddeb
  rm -f $C/build/builddeb.args $C/build/builddeb.cmds $C/build/*.deb $C/build/*.ddeb \
    $C/build/*.buildinfo $C/build/*.changes
  rm -rf $C/build/$D/debian/.debhelper/scratch-space
  say "binary-arch (dh_builddeb on the host, debhelper $hv)"
  cr sh -c "cd /build/$D && PATH=/build/.wrap:\$PATH DEB_BUILD_OPTIONS='$OPTS' debian/rules binary-arch"
  [ "$(grep -c . $C/build/builddeb.args 2>/dev/null)" = 1 ] || die "dh_builddeb was not called once"
  args=$(cat $C/build/builddeb.args)
  case "$args" in *[!-a-zA-Z0-9=_.\ ]*) die "unexpected dh_builddeb arguments: $args";; esac
  (cd $C/build/$D && env DEB_HOST_ARCH=arm64 DEB_BUILD_OPTIONS="$OPTS" \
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
  check) check ;;
  package) package ;;
  shell) up; cr bash ;;
  *) die "unknown stage $1" ;;
esac
