#!/bin/bash
# Pack a boot image that starts Android on the Mi Pad 3: the spike kernel and device tree,
# and Android's first-stage ramdisk with cappu-helper put in front of init. The helper does
# what CONF says (the USB network link and block devices from the host, image files, or
# LVM volumes and the boot menu), then runs Android's init (kept as /init.real). Never
# flashes. S and O reach mkspike-bootimg.sh from the environment.
# usage: [CONF=FILE] [IMG=NAME] [TOOLS=DIR] mkandroid-bootimg.sh [RAMDISK]
#   RAMDISK: default, the ramdisk.img of the cappu_ml build
#   CONF: what the helper is to do. android-boot.conf (the default): block devices from the
#         host; android-boot-local.conf: image files on 19.1's data partition (superseded
#         on 2026-12-20); android-boot-lvm.conf, android-boot-lvm-linux.conf and
#         android-boot-rescue.conf: the LVM volumes and the boot menu, whose default is
#         LineageOS 24, Linux or the rescue shell
#   TOOLS: for a CONF with an "lvm" line, the static lvm and e2fsprogs (default
#         multiboot/out/arm64, from multiboot/build-tools.sh)
#   IMG: name of the result under spike/ (default boot-android.img)
set -e
W=/mnt/aosp/tmp/work
D=/mnt/aosp/mainline/mipad3-dts
T=$W/toybox-build/toybox
OUT=$D/spike
RD=${1:-/mnt/aosp/lineage-24.0/out/target/product/cappu_ml/ramdisk.img}
[ -s "$RD" ] || { echo "no ramdisk at $RD" >&2; exit 1; }

# kernel + DTB (and the checks against LK's rules) come from the spike packer
$W/mkspike-bootimg.sh > $OUT/mkspike.log 2>&1 || { grep FAIL $OUT/mkspike.log; exit 1; }

# multi-boot (a configuration with an "lvm" line): lvm and the file system tools go
# into the ramdisk, static arm64 builds from multiboot/build-tools.sh
X=${TOOLS:-$W/multiboot/out/arm64}
LVMCONF=0
if grep -q '^lvm ' "${CONF:-$W/android-boot.conf}"; then
  LVMCONF=1
  for b in lvm e2fsck resize2fs mke2fs tune2fs dumpe2fs; do
    [ -x $X/$b ] || { echo "no $X/$b: run multiboot/build-tools.sh first" >&2; exit 1; }
  done
fi

R=$OUT/android-ramdisk
rm -rf $R && mkdir -p $R
case "$(head -c 4 "$RD" | od -An -tx1 | tr -d ' ')" in
  02214c18) lz4 -dc "$RD" ;;
  1f8b*)    gzip -dc "$RD" ;;
  *)        cat "$RD" ;;
esac | (cd $R && cpio -idm --no-absolute-filenames --quiet 2>/dev/null) || true
[ -f $R/init ] || { echo "no /init in $RD" >&2; exit 1; }

{
  # Android's ramdisk as it is, all owned by root, with init renamed
  (cd $R && find . -mindepth 1 | sort) | while read -r p; do
    p=${p#./}; f=$R/$p
    if [ -L "$f" ]; then echo "slink /$p $(readlink "$f") 0777 0 0"
    elif [ -d "$f" ]; then echo "dir /$p $(stat -c %a "$f") 0 0"
    elif [ "$p" = init ]; then echo "file /init.real $f 0750 0 0"
    else echo "file /$p $f $(stat -c %a "$f") 0 0"; fi
  done
  echo "file /init $W/cappu-init/cappu-helper 0750 0 0"
  echo "file /android-boot.conf ${CONF:-$W/android-boot.conf} 0644 0 0"
  echo "nod /dev/console 0600 0 0 c 5 1"
  # a shell for the time before init has a /system
  echo "dir /bin 0755 0 0"
  echo "file /bin/toybox $T 0755 0 0"
  for a in sh ls cat dmesg mount umount ps; do echo "slink /bin/$a toybox 0777 0 0"; done
  # the rescue shell of a multi-boot image is worked in: every command toybox has
  [ $LVMCONF = 1 ] && for a in $(qemu-aarch64-static $T); do
    [ "$a" = toybox ] || echo "slink /bin/$a toybox 0777 0 0"
  done
  echo "file /bin/cappu-helper $W/cappu-init/cappu-helper 0755 0 0"
  for d in tmp mnt lib lib/firmware lib/firmware/brcm lib/firmware/powervr; do echo "dir /$d 0755 0 0"; done
  if [ $LVMCONF = 1 ]; then
    for d in etc etc/lvm run newroot; do echo "dir /$d 0755 0 0"; done
    for b in lvm e2fsck resize2fs mke2fs tune2fs dumpe2fs; do echo "file /bin/$b $X/$b 0755 0 0"; done
    echo "file /etc/lvm/lvm.conf $W/multiboot/ondevice/lvm.conf 0644 0 0"
  fi
  # firmware for the drivers that probe before /vendor is there
  FW=/mnt/aosp/lineage-19.1/vendor/xiaomi/cappu/proprietary/etc/firmware
  echo "file /lib/firmware/powervr/rogue_4.40.2.51_v1.fw /mnt/aosp/mainline/firmware/rogue_4.40.2.51_v1.fw 0644 0 0"
  echo "file /lib/firmware/brcm/brcmfmac4356-sdio.bin $FW/fw_bcmdhd.bin 0644 0 0"
  echo "file /lib/firmware/brcm/brcmfmac4356-sdio.txt $FW/bcm94356wlsagbl_gpio_hwoob.txt 0644 0 0"
  echo "file /lib/firmware/brcm/brcmfmac4356-sdio.xiaomi,cappu.txt $FW/bcm94356wlsagbl_gpio_hwoob.txt 0644 0 0"
  # Bluetooth patch RAM: btbcm asks for the first name (ROM 001.003.015 is "BCM4356A2" in its
  # table); the second is what it falls back to should the ROM report another version
  echo "file /lib/firmware/brcm/BCM4356A2.xiaomi,cappu.hcd $FW/bt/BCM4354A2_001.003.015.0084.0268_ORC.hcd 0644 0 0"
  echo "file /lib/firmware/brcm/BCM.xiaomi,cappu.hcd $FW/bt/BCM4354A2_001.003.015.0084.0268_ORC.hcd 0644 0 0"
} | awk '!seen[$2]++' > $OUT/android-ramdisk.list
grep -c . $OUT/android-ramdisk.list | sed 's/$/ entries in the ramdisk/'
$OUT/gen_init_cpio $OUT/android-ramdisk.list | gzip -9 > $OUT/android-ramdisk.cpio.gz

python3 /mnt/aosp/lineage-19.1/system/tools/mkbootimg/mkbootimg.py \
  --header_version 0 --pagesize 2048 --board 1479347649 \
  --base 0x40000000 --kernel_offset 0x00080000 --ramdisk_offset 0x09000000 \
  --tags_offset 0x0e000000 \
  --kernel $OUT/Image.gz-dtb --ramdisk $OUT/android-ramdisk.cpio.gz \
  --cmdline "bootopt=64S3,32N2,64N2" \
  -o $OUT/${IMG:-boot-android.img}
ls -l $OUT/${IMG:-boot-android.img}
