#!/bin/bash
# build-deqp.sh: the Vulkan conformance tests (deqp-vk) for the tablet's Ubuntu, cross-built
# on the x86 host against the arm64 sysroot of build-sysroot.sh.
#
# The version and the upstream fixes on top of it are the ones Mesa's own CI uses for the
# PowerVR driver (.gitlab-ci/container/build-deqp.sh in the Mesa tree), so results can be
# read against Mesa's expectation lists in src/imagination/ci/.
#
#   build-deqp.sh            fetch, configure, build
#   OUT=/some/dir build-deqp.sh
#
# Result: $OUT/build/external/vulkancts/modules/vulkan/{deqp-vk,vulkan/} (binary and data).
set -euo pipefail

W=$(dirname "$(readlink -f "$0")")
OUT=${OUT:-/ssd/tmp/deqp-vk}
SYSROOT=$W/sysroot
J=${JOBS:-20}
MESA_CI=$W/mesa-dev/.gitlab-ci/container/build-deqp.sh

say() { printf '\n== %s\n' "$*"; }
die() { echo "build-deqp: $*" >&2; exit 1; }

[ -d "$SYSROOT/usr/include/c++" ] || die "no C++ headers in $SYSROOT"
[ -r "$MESA_CI" ] || die "no $MESA_CI to take the version from"

# Version and backports, read from Mesa's recipe so the two cannot drift apart.
VK_VERSION=$(sed -n 's/^DEQP_VK_VERSION=//p' "$MESA_CI")
mapfile -t BACKPORTS < <(sed -n '/^vk_cts_commits_to_backport=(/,/^)/p' "$MESA_CI" | grep -oE '^\s+[0-9a-f]{40}' | tr -d ' ')
[ -n "$VK_VERSION" ] || die "could not read the test version"
say "vulkan-cts-$VK_VERSION with ${#BACKPORTS[@]} upstream fixes"

SRC=$OUT/src; B=$OUT/build
mkdir -p "$SRC"
cd "$SRC"
if [ ! -e .git ]; then
  git init -q
  git remote add origin https://github.com/KhronosGroup/VK-GL-CTS.git
fi
if [ "$(git describe --tags --exact-match HEAD~${#BACKPORTS[@]} 2>/dev/null || true)" != "vulkan-cts-$VK_VERSION" ]; then
  say "fetch"
  git fetch -q --depth 1 origin "refs/tags/vulkan-cts-$VK_VERSION:refs/tags/vulkan-cts-$VK_VERSION"
  git am -q --abort 2>/dev/null || true   # a run that stopped half-way through the fixes
  git checkout -q -f "vulkan-cts-$VK_VERSION"
  for c in "${BACKPORTS[@]}"; do
    curl -fsSL "https://github.com/KhronosGroup/VK-GL-CTS/commit/$c.patch" -o "$OUT/$c.patch"
    GIT_COMMITTER_DATE="@0 +0000" git -c user.name=build -c user.email=build@example.com am -q "$OUT/$c.patch"
  done
fi
git log --oneline -n $(( ${#BACKPORTS[@]} + 1 )) | cat

say "third-party sources"
python3 external/fetch_sources.py

say "configure"
cat > "$OUT/toolchain.cmake" <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_SYSROOT $SYSROOT)
set(CMAKE_C_COMPILER clang-21)
set(CMAKE_CXX_COMPILER clang++-21)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_AR llvm-ar-21 CACHE FILEPATH "")
set(CMAKE_RANLIB llvm-ranlib-21 CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
# No window system: the tests run here render off screen, and the binary then needs nothing
# on the tablet beyond the C++ runtime and the Vulkan loader. The suite's "vulkan_headless"
# target is its Linux platform layer with Vulkan and nothing else.
rm -rf "$B"
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$OUT/toolchain.cmake" \
  -DDEQP_TARGET=vulkan_headless -DDE_CPU=DE_CPU_ARM_64 -DCMAKE_BUILD_TYPE=Release -DSELECTED_BUILD_TARGETS=deqp-vk \
  > "$OUT/configure.log" 2>&1 || { tail -30 "$OUT/configure.log"; die "configure failed"; }
grep -E "DEQP_TARGET_NAME|DEQP_SUPPORT|DE_CPU|DE_OS " "$OUT/configure.log" | sort -u || true
# The tests' own idea of the CPU is not taken from the compiler: without the option above it
# falls back to x86-64, in a cross build too.
grep -q "DE_CPU *= DE_CPU_ARM_64" "$OUT/configure.log" || die "the tests were not configured for arm64"

say "build"
nice ninja -C "$B" -j"$J" deqp-vk > "$OUT/build.log" 2>&1 || { tail -40 "$OUT/build.log"; die "build failed"; }

say "test list"
mkdir -p "$B/mustpass"
: > "$B/mustpass/vk-main.txt"
while read -r list; do cat "$SRC/external/vulkancts/mustpass/main/$list" >> "$B/mustpass/vk-main.txt"; done \
  < "$SRC/external/vulkancts/mustpass/main/vk-default.txt"
wc -l "$B/mustpass/vk-main.txt"
ls -la "$B/external/vulkancts/modules/vulkan/deqp-vk"
du -sh "$B/external/vulkancts/modules/vulkan/vulkan" "$B"
