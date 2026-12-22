#!/bin/bash
# Build LineageOS 19.1's 3.18 kernel for the Mi Pad 3 with GCC 4.9 from the 19.1 tree's
# prebuilts: cappu_defconfig, then Image.gz-dtb, from the worktree git-wt19 (which has
# cappu-19.1-ffs-aio checked out: cappu-lineage-19.1-ddk19 plus the patches in kernel/) into
# out-wt19. mkboot19.sh puts the result into a 19.1 boot image.
T=/mnt/aosp/lineage-19.1; B=/mnt/aosp/kbuild-gcc
export PATH=$T/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin:$T/prebuilts/tools-lineage/linux-x86/bin:$T/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin:$T/prebuilts/clang/host/linux-x86/clang-r416183b1/bin:$PATH
export LD_LIBRARY_PATH=$T/prebuilts/clang/host/linux-x86/clang-r416183b1/lib64:$T/prebuilts/tools-lineage/linux-x86/lib:$LD_LIBRARY_PATH
export PERL5LIB=$T/prebuilts/tools-lineage/common/perl-base BISON_PKGDATADIR=$T/prebuilts/build-tools/common/bison
MK() { $T/prebuilts/build-tools/linux-x86/bin/make -j${J:-24} CPATH="/usr/include:/usr/include/x86_64-linux-gnu" HOSTCFLAGS="-fuse-ld=lld -fcommon" HOSTLDFLAGS="-L/usr/lib/x86_64-linux-gnu -L/usr/lib64 -fuse-ld=lld" HOSTCC=$T/prebuilts/clang/host/linux-x86/clang-r416183b1/bin/clang HOSTCXX=$T/prebuilts/clang/host/linux-x86/clang-r416183b1/bin/clang++ LEX=$T/prebuilts/build-tools/linux-x86/bin/flex YACC=$T/prebuilts/build-tools/linux-x86/bin/bison M4=$T/prebuilts/build-tools/linux-x86/bin/m4 -C $B/git-wt19 O=$B/out-wt19 ARCH=arm64 CROSS_COMPILE=aarch64-linux-android- CROSS_COMPILE_ARM32=arm-linux-androidkernel- "$@"; }
MK cappu_defconfig && MK Image.gz-dtb
echo "===== kernel build exit $? ====="
