#!/bin/bash
# The arm64 rehearsal guest (QEMU "virt", emulated): the tablet's own initramfs
# binaries (cappu-helper, toybox, and the static storage tools once built).
#   run-arm64.sh disk | initrd | boot NAME [KEYS...]
set -e
M=/mnt/aosp/tmp/work/multiboot; V=$M/vm; R=$V/arm64; W=/mnt/aosp/tmp/work
# the tablet's own GPT as saved before the conversion (its first 34 and last 33 sectors,
# pgpt-first34.bin and sgpt-last33.bin); not published, it carries the disk's GUIDs
GPT=${GPT_DUMPS:-}
need_gpt() { [ -f "$GPT/pgpt-first34.bin" ] && [ -f "$GPT/sgpt-last33.bin" ] ||
  { echo "set GPT_DUMPS to the directory with the tablet's pgpt-first34.bin and sgpt-last33.bin" >&2; exit 1; }; }
DISK=$R/emmc.img; K=$M/vk/arch/arm64/boot/Image; TB=$W/toybox-build/toybox; X=$M/out/arm64
SECTORS=122142720; UD_START=8830976; UD_BLOCKS=14163963
mkdir -p $R
case "$1" in
disk)
  need_gpt
  rm -f $DISK; truncate -s $((SECTORS*512)) $DISK
  dd if=$GPT/pgpt-first34.bin of=$DISK conv=notrunc status=none
  dd if=$GPT/sgpt-last33.bin of=$DISK bs=512 seek=$((SECTORS-33)) conv=notrunc status=none
  mke2fs -q -F -t ext4 -b 4096 -I 256 -i 16384 -m 0 \
    -O none,has_journal,ext_attr,dir_index,filetype,extent,sparse_super,large_file,huge_file,uninit_bg,dir_nlink,extra_isize \
    -E offset=$((UD_START*512)),lazy_itable_init=1,lazy_journal_init=1 $DISK $UD_BLOCKS
  du -h $DISK
  ;;
initrd)
  T=$R/root; rm -rf $T; mkdir -p $T/{bin,etc/lvm,dev,proc,sys,tmp,run,mnt,newroot}
  cp $TB $T/bin/toybox
  for a in $(qemu-aarch64-static $TB); do [ -e $T/bin/$a ] || ln -s toybox $T/bin/$a; done
  ln -sf toybox $T/bin/sh
  cp ${HELPER:-$W/cappu-init/cappu-helper} $T/bin/cappu-helper; cp $T/bin/cappu-helper $T/init
  [ -d $X ] && for b in lvm e2fsck resize2fs mke2fs tune2fs dumpe2fs; do [ -x $X/$b ] && cp $X/$b $T/bin/; done
  aarch64-linux-gnu-gcc -static -O2 -o $T/init.real $V/fake-init.c; cp $T/init.real $T/fake-init
  cp $M/ondevice/lvm.conf $T/etc/lvm/
  cp ${CONF:-$V/rescue-arm64.conf} $T/android-boot.conf
  (cd $T && find . | cpio -o -H newc --quiet | gzip -1) > $R/initrd.gz
  ls -l $R/initrd.gz
  ;;
boot)
  name=$2; shift 2
  rm -f $R/mon.sock $R/shell.sock; : > $R/boot-$name.log
  ( for k in "$@"; do
      for i in $(seq 200); do grep -q 'menu: .* entries' $R/boot-$name.log 2>/dev/null && break; sleep 0.5; done
      sleep 3; echo "sendkey $k" | socat - UNIX-CONNECT:$R/mon.sock >/dev/null 2>&1
    done ) &
  timeout ${TIMEOUT:-600} qemu-system-aarch64 -M virt -cpu max -accel tcg,thread=multi -m 2048 -smp 4 \
    -display none -no-reboot -kernel $K -initrd $R/initrd.gz \
    -append "console=ttyAMA0 panic=-1 rdinit=/init loglevel=7 ${APPEND:-}" \
    -drive if=none,id=emmc0,file=$DISK,format=raw,cache=unsafe -device sdhci-pci -device emmc,drive=emmc0 \
    -device virtio-keyboard-pci -serial file:$R/boot-$name.log -monitor unix:$R/mon.sock,server,nowait \
    -chardev socket,id=sh,path=$R/shell.sock,server=on,wait=off -device pci-serial,chardev=sh || true
  wait
  grep -E 'menu:|lvm|linux:|android:|init:|FAKEINIT|rescue|restart|serve' $R/boot-$name.log | cut -c1-220
  ;;
*) echo "usage: $0 disk|initrd|boot NAME [KEYS]"; exit 1 ;;
esac
