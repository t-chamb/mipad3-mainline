#!/bin/bash
# Build targets in the LineageOS 24 tree for the Mi Pad 3 on mainline, with the output
# on the SSD pool and the build held inside a memory-capped, low-priority scope: the
# host runs other services, which suffer when the build takes all the memory.
# usage: los24-build.sh [-j N] TARGET...      env: LUNCH (default lineage_cappu_ml-cp2a-userdebug)
T=/mnt/aosp/lineage-24.0
# The output lives on the SSD pool through the symlink $T/out: Siso (the ninja of
# Android 17) takes its configuration directory relative to the source tree, so an
# OUT_DIR outside the tree fails with "failed to load @config//main.star".
unset OUT_DIR
export TMPDIR=${TMPDIR:-/mnt/aosp/tmp/build}; mkdir -p "$TMPDIR"
# The minimal product (cappu_ml_mini) writes to the same out/target/product/cappu_ml:
# building it replaces the LineageOS images there.
LUNCH=${LUNCH:-lineage_cappu_ml-cp2a-userdebug}
# LINEAGE_BUILD (set after lunch, which clears it for products not named lineage_*):
# build/make/core/config.mk then includes vendor/lineage/config/BoardConfigLineage.mk,
# which defines the Soong variables that vendor/lineage's own modules need.
J=12
# Memory, measured on 2026-11-23 when four rebuilds of the Java half of the tree were
# killed by this scope's limit ("Memory cgroup out of memory: Killed process (java)"):
# siso alone holds 16.5 GB, and every job slot can be two JVMs of 3 to 7 GB (javac,
# kotlinc, R8). At -j10 there were 13 of them, 43 GB, on top of siso. -j4 peaks at
# 48.5 GB. NINJA_HIGHMEM_NUM_JOBS does not limit them with siso (tried with 3).
# So: -j4 when the Java modules rebuild; -j12 is fine for a build that is mostly C++.
[ "${1:-}" = -j ] && { J=$2; shift 2; }
cd $T || exit 1
exec systemd-run --user --scope --quiet -p MemoryMax=56G -p MemorySwapMax=0 -p CPUWeight=20 \
  nice -n 19 bash -c "source build/envsetup.sh >/dev/null 2>&1 && lunch $LUNCH >/dev/null && export LINEAGE_BUILD=cappu_ml && m -j$J $*"
