#!/bin/bash
# Static arm64 builds of the storage tools for the Mi Pad 3 initramfs and for
# LineageOS 19.1 (adb root): lvm, dmsetup, e2fsck, resize2fs, mke2fs, tune2fs, dumpe2fs.
# Sources are fetched once into src/; results land in out/arm64/.
# usage: build-tools.sh [ARCH]   ARCH: arm64 (default) or x86_64 (for a native test)
set -e
M=/mnt/aosp/tmp/work/multiboot
A=${1:-arm64}
case $A in
  arm64)  HOST=aarch64-linux-gnu ;;
  x86_64) HOST=x86_64-linux-gnu ;;
  *) echo "unknown arch $A" >&2; exit 1 ;;
esac
LVM=LVM2.2.03.44 E2=e2fsprogs-1.47.4 AIO=libaio-0.3.113
S=$M/src B=$M/build-$A P=$M/sysroot-$A O=$M/out/$A
mkdir -p $S $B $P $O
cd $S
[ -s $LVM.tgz ] || curl -fsSL --retry 3 -O https://sourceware.org/pub/lvm2/releases/$LVM.tgz
[ -s $E2.tar.xz ] || curl -fsSL --retry 3 -O https://mirrors.edge.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v${E2#e2fsprogs-}/$E2.tar.xz
# the project's own release directory is gone; Debian keeps the original tarball
[ -s $AIO.tar.gz ] || curl -fsSL --retry 3 -o $AIO.tar.gz https://deb.debian.org/debian/pool/main/liba/libaio/libaio_${AIO#libaio-}.orig.tar.gz
sha256sum $LVM.tgz $E2.tar.xz $AIO.tar.gz

cd $B
rm -rf $AIO $LVM $E2
tar xf $S/$AIO.tar.gz; tar xf $S/$LVM.tgz; tar xf $S/$E2.tar.xz

echo "== libaio"
make -C $AIO/src -j8 CC=$HOST-gcc AR=$HOST-ar RANLIB=$HOST-ranlib libaio.a > $B/aio.log 2>&1
mkdir -p $P/include $P/lib
cp $AIO/src/libaio.h $P/include/ && cp $AIO/src/libaio.a $P/lib/

echo "== e2fsprogs"
( cd $E2 && mkdir -p build && cd build &&
  ../configure --host=$HOST CFLAGS="-O2" LDFLAGS="-static" \
     --disable-nls --disable-defrag --disable-fuse2fs --disable-uuidd \
     --disable-e2initrd-helper --enable-libuuid --enable-libblkid > $B/e2-configure.log 2>&1 &&
  make -j12 > $B/e2-make.log 2>&1 )
for f in e2fsck/e2fsck resize/resize2fs misc/mke2fs misc/tune2fs misc/dumpe2fs debugfs/debugfs; do
  cp $E2/build/$f $O/ && $HOST-strip $O/$(basename $f)
done

echo "== lvm2"
( cd $LVM &&
  ac_cv_func_malloc_0_nonnull=yes ac_cv_func_realloc_0_nonnull=yes \
  ./configure --host=$HOST CFLAGS="-O2 -I$P/include" LDFLAGS="-L$P/lib" \
     --enable-static_link --disable-selinux --disable-readline --disable-nls \
     --disable-udev_sync --disable-udev_rules --disable-udev-systemd-background-jobs \
     --disable-blkid_wiping --disable-dmeventd --disable-lvmpolld --disable-use-lvmlockd \
     --disable-use-lvmpolld --disable-dbus-service --disable-notify-dbus \
     --disable-systemd-journal --disable-app-machineid --disable-dmfilemapd \
     --with-thin=none --with-cache=none --with-vdo=none --with-writecache=none \
     --with-integrity=none --with-default-locking-dir=/run/lock/lvm \
     --with-default-run-dir=/run/lvm --with-default-system-dir=/etc/lvm > $B/lvm-configure.log 2>&1 &&
  make -j12 > $B/lvm-make.log 2>&1 )
cp $LVM/tools/lvm.static $O/lvm && $HOST-strip $O/lvm
D=$(find $LVM -name dmsetup.static | head -1); [ -n "$D" ] && cp $D $O/dmsetup && $HOST-strip $O/dmsetup
ls -l $O
file $O/* | sed 's/, BuildID.*//'
echo "== done $A"
