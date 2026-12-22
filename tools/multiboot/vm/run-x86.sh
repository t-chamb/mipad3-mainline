#!/bin/bash
# Rehearsal of the Mi Pad 3 multi-boot conversion in an x86-64 KVM guest.
#   run-x86.sh disk      make the virtual eMMC (tablet's size, table and file system features)
#   run-x86.sh initrd    pack the guest's initramfs
#   run-x86.sh convert   boot 1: fill, convert, verify
#   run-x86.sh boot NAME [KEYS...]   boot the helper as init (menu); KEYS go to the menu
set -e
M=/mnt/aosp/tmp/work/multiboot; V=$M/vm; R=$V/x86
# the tablet's own GPT as saved before the conversion (its first 34 and last 33 sectors,
# pgpt-first34.bin and sgpt-last33.bin); not published, it carries the disk's GUIDs
GPT=${GPT_DUMPS:-}
need_gpt() { [ -f "$GPT/pgpt-first34.bin" ] && [ -f "$GPT/sgpt-last33.bin" ] ||
  { echo "set GPT_DUMPS to the directory with the tablet's pgpt-first34.bin and sgpt-last33.bin" >&2; exit 1; }; }
DISK=$R/emmc.img; K=$M/vk-x86/arch/x86/boot/bzImage
SECTORS=122142720; UD_START=8830976; UD_BLOCKS=14163963
mkdir -p $R
qemu() { # LOG RDINIT [extra qemu args]
  local log=$1 init=$2; shift 2
  timeout ${TIMEOUT:-1500} qemu-system-x86_64 -enable-kvm -cpu host -m 2048 -smp 4 -display none -no-reboot \
    -kernel $K -initrd $R/initrd.gz -append "console=ttyS0 panic=-1 rdinit=$init loglevel=7 ${APPEND:-}" \
    -drive if=none,id=emmc0,file=$DISK,format=raw,cache=unsafe -device sdhci-pci -device emmc,drive=emmc0 \
    -device virtio-keyboard-pci -serial file:$log "$@"
}
case "$1" in
disk)
  need_gpt
  rm -f $DISK; truncate -s $((SECTORS*512)) $DISK
  dd if=$GPT/pgpt-first34.bin of=$DISK conv=notrunc status=none
  dd if=$GPT/sgpt-last33.bin of=$DISK bs=512 seek=$((SECTORS-33)) conv=notrunc status=none
  mke2fs -q -F -t ext4 -b 4096 -I 256 -i 16384 -m 0 \
    -O none,has_journal,ext_attr,dir_index,filetype,extent,sparse_super,large_file,huge_file,uninit_bg,dir_nlink,extra_isize \
    -E offset=$((UD_START*512)),lazy_itable_init=1,lazy_journal_init=1 $DISK $UD_BLOCKS
  sgdisk -p $DISK | tail -5; du -h $DISK
  ;;
initrd)
  T=$R/root; rm -rf $T; mkdir -p $T/{bin,etc/lvm,lib64,lib/x86_64-linux-gnu,gpt,gpt-orig,dev,proc,sys,tmp,run}
  cp /usr/bin/busybox $T/bin/
  for a in $(/usr/bin/busybox --list); do [ -e $T/bin/$a ] || ln -s busybox $T/bin/$a; done
  for b in lvm e2fsck resize2fs mke2fs dumpe2fs; do
    rm -f $T/bin/$b; cp -L $(which $b) $T/bin/$b
    ldd $(which $b) | awk '$3 ~ /^\// {print $3}' | while read l; do cp -Ln $l $T/lib/x86_64-linux-gnu/ 2>/dev/null || true; done
  done
  cp -L /lib64/ld-linux-x86-64.so.2 $T/lib64/
  cp $V/cappu-helper.x86 $T/bin/cappu-helper; cp $V/cappu-helper.x86 $T/init
  cp $V/vm-init.x86 $T/vm-init; cp $V/fake-init.x86 $T/fake-init; cp $V/fake-init.x86 $T/init.real
  cp $M/ondevice/lvm.conf $T/etc/lvm/; cp $V/rehearse.sh $T/
  need_gpt
  cp ${NEWGPT:-$M/gpt-new-12g}/*.bin $T/gpt/; cp $GPT/*.bin $T/gpt-orig/
  cp ${CONF:-$M/ondevice/android-boot-lvm.conf} $T/android-boot.conf
  chmod 755 $T/init $T/vm-init $T/fake-init $T/init.real $T/bin/*
  (cd $T && find . | cpio -o -H newc --quiet | gzip -1) > $R/initrd.gz
  ls -l $R/initrd.gz
  ;;
fill|verify|localprep)
  APPEND="rehearse=$1" qemu $R/$1.log /vm-init
  grep -E 'REHEARSE|VMINIT|FAIL|BUG|WARNING|Call Trace|LV |los24|linux_root' $R/$1.log | cut -c1-200
  ;;
convert)
  qemu $R/convert.log /vm-init
  grep -E 'REHEARSE|convert:|gptwrite:|VMINIT|resize2fs|Resizing|e2fsck|FAIL|STOP|BUG|WARNING|Call Trace' $R/convert.log | cut -c1-200
  ;;
boot)
  name=$2; shift 2
  rm -f $R/mon.sock
  ( for k in "$@"; do
      for i in $(seq 100); do grep -q 'menu: .* entries' $R/boot-$name.log 2>/dev/null && break; sleep 0.3; done
      sleep 1.5; echo "sendkey $k" | socat - UNIX-CONNECT:$R/mon.sock >/dev/null 2>&1
    done ) &
  : > $R/boot-$name.log
  rm -f $R/shell.sock
  TIMEOUT=${TIMEOUT:-240} qemu $R/boot-$name.log /init -monitor unix:$R/mon.sock,server,nowait \
    -serial unix:$R/shell.sock,server,nowait || true
  wait
  grep -E 'menu:|lvm|linux:|android:|init:|FAKEINIT|rescue|restart|deadman|watchdog' $R/boot-$name.log | cut -c1-220
  ;;
*) echo "usage: $0 disk|initrd|convert|boot NAME [KEYS]"; exit 1 ;;
esac
