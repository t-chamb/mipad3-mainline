#!/bin/bash
# Mesa for the tablet's Ubuntu 26.04 (aarch64): the PowerVR Vulkan driver and zink, from the
# local Mesa tree (upstream tag + the Mi Pad 3 commits), as one Debian package.
#
# Every step must succeed: nothing is built with "keep going" and nothing is left out of
# the install by hand. Inputs:
#   MESA_SRC   the Mesa git tree (clean, on top of $BASE_TAG)
#   sysroot/   from build-sysroot.sh (Ubuntu 26.04 arm64 with the -dev packages)
#   dl/wayland/wayland-$WL.tar.xz   Wayland release, checked against WL_SHA below
#   SPIRV_PC   pkg-config directory of the host SPIRV-Tools build (Ubuntu ships no -dev)
# Host packages: clang-21, llvm-21-dev, libclang-21-dev, libllvmspirvlib-21-dev,
#   libclc-21-dev, binutils-aarch64-linux-gnu, meson, ninja, libexpat1-dev, libxml2-dev.
#
# Why a second wayland-scanner: Mesa 26.3 needs wayland-protocols >= 1.49, Ubuntu 26.04
# has 1.47, so meson builds 1.49 as a subproject. Two of its protocol files use the
# "frozen" enum attribute of Wayland 1.25, which Ubuntu's wayland-scanner 1.24 refuses
# in strict mode. The scanner is a build tool only; the libraries still link against
# the sysroot's libwayland 1.24.
set -euo pipefail

W=$(dirname "$(readlink -f "$0")")
SRC=${MESA_SRC:-/mnt/aosp/mainline/mesa-26.3.1}
BASE_TAG=${BASE_TAG:-mesa-26.3.3}
UPV=${BASE_TAG#mesa-}
SPIRV_PC=${SPIRV_PC:-/mnt/aosp/mainline/mesa-android/host-tools/lib/pkgconfig}
WL=1.25.0
WL_SHA=c065f040afdff3177680600f249727e41a1afc22fccf27222f15f5306faa1f03
J=${JOBS:-16}
T=$W/tools
PREFIX=/opt/mesa-cappu
LIBDIR=lib/aarch64-linux-gnu

say() { echo "== $*"; }
die() { echo "build-mesa: $*" >&2; exit 1; }

# 1. The source: a clean tree whose only difference from upstream is its commits.
git -C "$SRC" diff --quiet && git -C "$SRC" diff --cached --quiet || die "$SRC has uncommitted changes"
[ -z "$(git -C "$SRC" status --porcelain --untracked-files=normal -- src include meson.build meson.options)" ] \
  || die "$SRC has untracked files under src/ or include/"
git -C "$SRC" merge-base --is-ancestor "$BASE_TAG" HEAD || die "HEAD is not on top of $BASE_TAG"
N=$(git -C "$SRC" rev-list --count "$BASE_TAG"..HEAD)
H=$(git -C "$SRC" rev-parse --short=7 HEAD)
# PKGREV counts builds of the same source with other build options; back to 1 with new
# commits (cappu14 had a -2 for GLES 1, which has been on since; cappu18 has a -2 that
# ships its own Vulkan driver manifest and replaces mesa-vulkan-drivers).
PKGREV=${PKGREV:-1}
VERSION="$UPV+cappu$N.g$H-$PKGREV"
say "source $SRC: $BASE_TAG + $N commits, HEAD $H -> package version $VERSION"

# "build-mesa.sh package" repeats only the install and packaging steps of a finished build.
if [ "${1:-}" != package ]; then

# 2. wayland-scanner $WL for the build machine.
if [ ! -x "$T/wayland-scanner/bin/wayland-scanner" ]; then
  say "wayland-scanner $WL"
  echo "$WL_SHA  $W/dl/wayland/wayland-$WL.tar.xz" | sha256sum -c -
  rm -rf "$T/src/wayland-$WL" "$T/build-wayland"; mkdir -p "$T/src"
  tar -C "$T/src" -xf "$W/dl/wayland/wayland-$WL.tar.xz"
  meson setup "$T/build-wayland" "$T/src/wayland-$WL" --prefix="$T/wayland-scanner" --libdir=lib \
    -Dlibraries=false -Dtests=false -Ddocumentation=false -Ddtd_validation=true -Dbuildtype=release
  ninja -C "$T/build-wayland" -j"$J" install
fi
"$T/wayland-scanner/bin/wayland-scanner" --version 2>&1 | grep -qx "wayland-scanner $WL" || die "wrong wayland-scanner"

# 3. Mesa's own build-machine tools (OpenCL C and shader precompilers) from the same commit.
if [ "$(cat "$T/mesa-host.commit" 2>/dev/null)" != "$H" ]; then
  say "host compiler tools at $H"
  rm -rf "$T/build-mesa-host" "$T/mesa-host" "$T/mesa-host.commit"
  printf "[binaries]\nllvm-config = '/usr/bin/llvm-config-21'\n" > "$T/native-llvm21.ini"
  PKG_CONFIG_PATH=$SPIRV_PC meson setup "$T/build-mesa-host" "$SRC" --native-file "$T/native-llvm21.ini" \
    --prefix="$T/mesa-host" -Dbuildtype=release -Dstrip=true -Dplatforms= -Dgallium-drivers= \
    -Dvulkan-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled \
    -Dgles2=disabled -Dllvm=enabled -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dtools=imagination \
    -Dprecomp-compiler=enabled -Dinstall-precomp-compiler=true -Dvideo-codecs=
  nice ninja -C "$T/build-mesa-host" -j"$J" install
  echo "$H" > "$T/mesa-host.commit"
fi

# 4. The cross build, from an empty build directory. GLES 1 stays on, as in Ubuntu's Mesa:
# it is the default EGL_RENDERABLE_TYPE, so eglChooseConfig() without attributes finds no
# config at all without it (Mir, and with it Lomiri, starts that way).
say "cross build"
B=$W/mesa-build; S=$W/mesa-stage
rm -rf "$B" "$S"
PATH=$T/mesa-host/bin:$PATH meson setup "$B" "$SRC" --cross-file "$W/mesa-aarch64-ubuntu.cross" \
  -Dbuild.pkg_config_path="$T/wayland-scanner/lib/pkgconfig" \
  --prefix=$PREFIX --libdir=$LIBDIR -Dbuildtype=release -Dstrip=true \
  -Dplatforms=wayland -Dgallium-drivers=zink -Dvulkan-drivers=imagination -Dimagination-srv=false \
  -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system \
  -Degl=enabled -Dgles2=enabled -Dgles1=enabled -Dopengl=true -Dgbm=enabled -Dglvnd=enabled \
  -Dglx=disabled -Dvideo-codecs= -Dgallium-va=disabled
grep -q "wayland-scanner found: YES $WL" "$B/meson-logs/meson-log.txt" || die "the build did not pick wayland-scanner $WL"
PATH=$T/mesa-host/bin:$PATH nice ninja -C "$B" -j"$J"

fi
B=$W/mesa-build; S=$W/mesa-stage; rm -rf "$S"
[ -e "$B/build.ninja" ] || die "no finished build in $B"
# Only Mesa goes into the package: the wayland-protocols subproject is a build input.
DESTDIR=$S meson install -C "$B" --no-rebuild --skip-subprojects >"$W/mesa-install.log"

# 5. The package.
say "package"
L=$S$PREFIX/$LIBDIR
rm -rf "$S$PREFIX/include" "$L/pkgconfig"       # runtime only; nothing is built against it
D=$S$PREFIX/share/doc/mesa-cappu    # not /usr/share/doc: Ubuntu's minimal images tell dpkg to leave that out
mkdir -p "$S/etc/ld.so.conf.d" "$D/patches" "$S/DEBIAN"
echo "$PREFIX/$LIBDIR" > "$S/etc/ld.so.conf.d/00-cappu-mesa.conf"
# The Vulkan driver manifest, naming this build by its full path, where the loader looks
# for it. The package takes the place of Ubuntu's mesa-vulkan-drivers (Provides:
# vulkan-icd, Conflicts: mesa-vulkan-drivers): of that package's eleven drivers only the
# PowerVR one can run here, yet the loader opened all of them in every Vulkan process and
# every GL one (zink), lavapipe and radeon with the 145 MB libLLVM, and lavapipe set up a
# software device that zink then threw away.
mkdir -p "$S/usr/share/vulkan/icd.d"
mv "$S$PREFIX"/share/vulkan/icd.d/powervr_mesa_icd.*.json \
   "$S/usr/share/vulkan/icd.d/powervr_mesa_cappu_icd.aarch64.json"   # .armv8 after the cross file's cpu
rm -rf "$S$PREFIX/share/vulkan"
git -C "$SRC" format-patch -q --no-signature -o "$D/patches" "$BASE_TAG"..HEAD
cp "$SRC/docs/license.rst" "$D/copyright"
cat > "$D/README" <<EOF
Mesa $VERSION: upstream $BASE_TAG plus the $N commits in patches/ (PowerVR Vulkan driver,
zink, EGL, GBM; wayland platform only, no X11/GLX and no software rasteriser), compiled
from source by build-mesa.sh.

It is installed under $PREFIX beside Ubuntu's Mesa packages, which stay installed and
unchanged. One file puts it in front of them: /etc/ld.so.conf.d/00-cappu-mesa.conf, which
makes the dynamic linker find libEGL_mesa, libgbm and libgallium here first; Ubuntu's
EGL vendor file names them without a directory, so it leads here as well. The Vulkan
driver has a manifest of its own, /usr/share/vulkan/icd.d/powervr_mesa_cappu_icd.aarch64.json,
and the package replaces Ubuntu's mesa-vulkan-drivers, whose other drivers cannot run on
this GPU.
"apt purge mesa-cappu" takes all of it away again; then "apt install mesa-vulkan-drivers"
for Ubuntu's Vulkan drivers, and restart the session.
EOF

# Dependencies: the packages of the sysroot that own the libraries these link against.
ADMIN=$W/sysroot/var/lib/dpkg
deps=""
for so in $(find "$L" -type f -name '*.so*' -exec llvm-readelf-21 -d {} + | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u); do
  [ -e "$L/$so" ] && continue
  f=$(find "$W/sysroot/usr/lib/aarch64-linux-gnu" "$W/sysroot/lib/aarch64-linux-gnu" -maxdepth 1 -name "$so" 2>/dev/null | head -1)
  [ -n "$f" ] || die "no library $so in the sysroot"
  f=$(readlink -f "$f"); f=${f#"$W/sysroot"}
  p=$({ dpkg-query --admindir="$ADMIN" -S "$f" "${f#/usr}" 2>/dev/null || true; } | head -1 | cut -d: -f1)
  [ -n "$p" ] || die "no package owns $f"
  deps="$deps$p"$'\n'
done
DEPENDS=$(echo "$deps" | sort -u | grep . | while read -r p; do
  v=$(dpkg-query --admindir="$ADMIN" -W -f '${Version}' "$p:arm64"); echo "$p (>= ${v%%-*})"; done | paste -sd, | sed 's/,/, /g')
cat > "$S/DEBIAN/control" <<EOF
Package: mesa-cappu
Version: $VERSION
Architecture: arm64
Maintainer: local build <root@localhost>
Section: libs
Priority: optional
Installed-Size: $(du -sk --exclude=DEBIAN "$S" | cut -f1)
Depends: $DEPENDS, libvulkan1, libegl1, libgles2, libegl-mesa0
Provides: vulkan-icd
Conflicts: mesa-vulkan-drivers
Description: Mesa $UPV with the Mi Pad 3 PowerVR changes
 PowerVR Vulkan driver, zink, EGL and GBM built from upstream $BASE_TAG plus $N local
 commits (shipped as patches in $PREFIX/share/doc/mesa-cappu). Installed under $PREFIX
 beside the distribution's Mesa.
EOF
echo /etc/ld.so.conf.d/00-cappu-mesa.conf > "$S/DEBIAN/conffiles"
echo "activate-noawait ldconfig" > "$S/DEBIAN/triggers"
( cd "$S" && find . -type f ! -path './DEBIAN/*' -printf '%P\0' | sort -z | xargs -0 md5sum > DEBIAN/md5sums )
chmod -R go-w "$S"
DEB=$W/mesa-cappu_${VERSION}_arm64.deb
dpkg-deb --root-owner-group -Zzstd --build "$S" "$DEB" >/dev/null
dpkg-deb --info "$DEB" | sed -n '/Package:/,$p'
sha256sum "$DEB" | tee "$DEB.sha256"
say "MESA-BUILD-OK $DEB"
