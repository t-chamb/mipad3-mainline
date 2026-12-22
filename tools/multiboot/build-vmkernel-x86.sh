#!/bin/bash
# The x86-64 twin of build-vmkernel.sh: the same rehearsal under KVM, with the host
# distribution's own lvm and e2fsprogs in the guest.
set -e
S=/mnt/aosp/mainline/src/linux
O=/mnt/aosp/tmp/work/multiboot/vk-x86
M="make -C $S O=$O ARCH=x86_64"
mkdir -p $O
$M defconfig kvm_guest.config > $O/build.log 2>&1
$S/scripts/config --file $O/.config \
  -e BLK_DEV_DM -e DM_SNAPSHOT -e MMC -e MMC_SDHCI -e MMC_SDHCI_PCI -e MMC_BLOCK \
  -e EXT4_FS -e BLK_DEV_LOOP -e DEVTMPFS -e DEVTMPFS_MOUNT -e VIRTIO_BLK -e VIRTIO_INPUT \
  -e VIRTIO_PCI -e INPUT_EVDEV -d MODULES -d DEBUG_INFO -e DEBUG_INFO_NONE \
  --set-val MMC_BLOCK_MINORS 64
$M olddefconfig >> $O/build.log 2>&1
grep -E '^CONFIG_(BLK_DEV_DM|MMC_SDHCI_PCI|MMC_BLOCK|MMC_BLOCK_MINORS|EXT4_FS|VIRTIO_INPUT)=' $O/.config
nice -n 15 $M -j10 bzImage >> $O/build.log 2>&1
ls -l $O/arch/x86/boot/bzImage
