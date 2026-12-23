#!/bin/bash
# build-deqp-gles.sh: the OpenGL ES conformance tests (deqp-gles2, deqp-gles3, deqp-gles31)
# for the tablet's Ubuntu, from the same VK-GL-CTS source and toolchain as build-deqp.sh.
# Run build-deqp.sh first: it fetches the source and writes the toolchain file.
#
# These test GLES through zink on the PowerVR Vulkan driver, the stack Phosh and LineageOS 24
# draw with. deqp-vk cannot stand in for them: its default device enables every feature the
# driver has (sampler2DViewOf3D among them), while zink leaves some off, so a few compiler
# paths are reached only through GL.
#
# The "surfaceless" target renders into pbuffers through EGL_MESA_platform_surfaceless: no
# window system on the tablet, only libEGL and libGLESv2.
#
#   build-deqp-gles.sh
#   OUT=/some/dir build-deqp-gles.sh     (the OUT of build-deqp.sh)
#
# Result: $OUT/build-gles/modules/{gles2,gles3,gles31}/deqp-gles* with their data beside them,
# and the mustpass lists in $OUT/build-gles/mustpass/.
set -euo pipefail

W=$(dirname "$(readlink -f "$0")")
OUT=${OUT:-/ssd/tmp/deqp-vk}
SYSROOT=$W/sysroot
J=${JOBS:-20}
SRC=$OUT/src; B=$OUT/build-gles

say() { printf '\n== %s\n' "$*"; }
die() { echo "build-deqp-gles: $*" >&2; exit 1; }

[ -e "$SRC/.git" ] || die "no source in $SRC (run build-deqp.sh first)"
[ -r "$OUT/toolchain.cmake" ] || die "no $OUT/toolchain.cmake (run build-deqp.sh first)"
git -C "$SRC" log --oneline -1 | cat

say "configure"
# The target finds EGL through pkg-config, which has to read the sysroot's files.
export PKG_CONFIG_LIBDIR=$SYSROOT/usr/lib/aarch64-linux-gnu/pkgconfig:$SYSROOT/usr/share/pkgconfig
export PKG_CONFIG_SYSROOT_DIR=$SYSROOT
rm -rf "$B"
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$OUT/toolchain.cmake" \
  -DDEQP_TARGET=surfaceless -DDE_CPU=DE_CPU_ARM_64 -DCMAKE_BUILD_TYPE=Release \
  "-DSELECTED_BUILD_TARGETS=deqp-gles2;deqp-gles3;deqp-gles31" \
  > "$OUT/configure-gles.log" 2>&1 || { tail -30 "$OUT/configure-gles.log"; die "configure failed"; }
grep -E "Using Surfaceless target" "$OUT/configure-gles.log" || die "not the surfaceless target"
grep -q "DE_CPU *= DE_CPU_ARM_64" "$OUT/configure-gles.log" || die "the tests were not configured for arm64"

say "build"
nice ninja -C "$B" -j"$J" deqp-gles2 deqp-gles3 deqp-gles31 > "$OUT/build-gles.log" 2>&1 \
  || { tail -40 "$OUT/build-gles.log"; die "build failed"; }

say "test lists"
M=$SRC/external/openglcts/data/gl_cts/data/mustpass/gles/aosp_mustpass/main
mkdir -p "$B/mustpass"
for m in gles2 gles3 gles31; do cp "$M/$m-main.txt" "$B/mustpass/"; done
wc -l "$B"/mustpass/*.txt
for m in gles2 gles3 gles31; do
  ls -la "$B/modules/$m/deqp-$m"
  [ -d "$B/modules/$m/$m" ] || die "no data directory $B/modules/$m/$m"
done
du -sh "$B/modules/gles2" "$B/modules/gles3" "$B/modules/gles31"
