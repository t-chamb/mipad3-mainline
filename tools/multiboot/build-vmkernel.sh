#!/bin/bash
# An arm64 kernel for QEMU's "virt" machine, from the same tree as the tablet's kernel:
# the rehearsal guest for the partition conversion. The disk is an emulated SD card on
# an SDHCI PCI controller, so the device names are the tablet's (mmcblk0pN).
set -e
S=/mnt/aosp/mainline/src/linux
O=/mnt/aosp/tmp/work/multiboot/vk
M="make -C $S O=$O ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-"
mkdir -p $O
$M defconfig > $O/build.log 2>&1
$S/scripts/config --file $O/.config \
  -e BLK_DEV_DM -e DM_SNAPSHOT -e MMC -e MMC_SDHCI -e MMC_SDHCI_PCI -e MMC_BLOCK \
  -e EXT4_FS -e BLK_DEV_LOOP -e DEVTMPFS -e DEVTMPFS_MOUNT -e VIRTIO_BLK -e VIRTIO_NET \
  -e VIRTIO_PCI -e INPUT_EVDEV -e KEYBOARD_GPIO -e FRAMEBUFFER_CONSOLE \
  -d MODULES -d DEBUG_INFO -d DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT -e DEBUG_INFO_NONE \
  --set-val MMC_BLOCK_MINORS 64
$M olddefconfig >> $O/build.log 2>&1
grep -E '^CONFIG_(BLK_DEV_DM|MMC_SDHCI_PCI|MMC_BLOCK|MMC_BLOCK_MINORS|EXT4_FS|MODULES)=' $O/.config
nice -n 15 $M -j10 Image >> $O/build.log 2>&1
ls -l $O/arch/arm64/boot/Image
