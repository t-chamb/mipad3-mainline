#!/bin/bash
# Host side of an Android boot from served images: export system, vendor and userdata
# as network block devices, and give the tablet's USB network link its address when it
# appears. Runs until interrupted; safe to start before the tablet boots.
# usage: [FRESH=1] android-host.sh [PRODUCT_OUT]
set -u
P=${1:-/mnt/aosp/lineage-24.0/out/target/product/cappu_ml}
W=/mnt/aosp/tmp/work
HOST_IP=10.77.0.1
HOST_MAC=02:77:00:00:00:01
DATA=/ssd/projects/aosp-out/cappu_ml-userdata.img
META=/ssd/projects/aosp-out/cappu_ml-metadata.img
say() { echo "$(date +%T) $*"; }

for f in system.img vendor.img; do [ -s $P/$f ] || { say "missing $P/$f"; exit 1; }; done
# the build's images are sparse Android images when they are big; NBD wants them raw
raw() {
  if [ "$(head -c 4 $1 | od -An -tx4 | tr -d ' ')" = ed26ff3a ]; then
    [ $1.raw -nt $1 ] || { say "unsparsing $(basename $1)" >&2; simg2img $1 $1.raw; }
    echo $1.raw
  else echo $1; fi
}
SYS=$(raw $P/system.img); VEN=$(raw $P/vendor.img)
# What is served is ciphertext (see android-boot.conf): the tablet puts dm-crypt on top
# of every block device, with the key from that file.
KEY=$(sed -n 's/^crypt [a-z0-9-]* \([0-9a-f]*\)$/\1/p' $W/android-boot.conf)
[ ${#KEY} = 128 ] || { say "no crypt key in $W/android-boot.conf"; exit 1; }
enc() {
  [ $1.enc -nt $1 ] && [ $1.enc -nt $W/android-boot.conf ] || { say "encrypting $(basename $1)" >&2; python3 $W/nbd-encrypt.py $1 $1.enc $KEY || exit 1; }
  echo $1.enc
}
SYS=$(enc $SYS); VEN=$(enc $VEN)
# FRESH=1: start from empty userdata and metadata (after a change of build, or a boot
# that died half way through its first start)
# a key change makes the old ones unreadable as well
[ $DATA -nt $W/android-boot.conf ] || rm -f $DATA $META
[ "${FRESH:-0}" = 1 ] && rm -f $DATA $META
[ -f $DATA ] || {
  say "creating an empty 8 GiB userdata image (Android formats it)"
  truncate -s 8G $DATA
  # fs_mgr only formats a partition it finds wiped: a first block of all zeros (or all
  # ones). Zeros in this file are noise once decrypted, so the start gets the ciphertext
  # of zeros.
  head -c 4194304 /dev/zero > $DATA.zero; python3 $W/nbd-encrypt.py $DATA.zero $DATA.zero.enc $KEY
  dd if=$DATA.zero.enc of=$DATA conv=notrunc status=none; rm -f $DATA.zero $DATA.zero.enc
}
# /metadata is mounted by the first stage of init, which has no mkfs: formatted here
[ -f $META ] || {
  say "creating a 64 MiB ext4 metadata image"
  truncate -s 64M $META.plain; mkfs.ext4 -q -F -b 4096 -L metadata $META.plain
  python3 $W/nbd-encrypt.py $META.plain $META $KEY; rm -f $META.plain
}

pids=()
cleanup() { kill "${pids[@]}" 2>/dev/null; }
trap cleanup EXIT
serve() {
  # A tablet that resets leaves its connections half-open on this side, and qemu-nbd
  # stops answering when its client limit is reached (seen after eight boots: the
  # helper connected and got no greeting). Fresh servers for every boot.
  if [ ${#pids[@]} -gt 0 ]; then kill "${pids[@]}" 2>/dev/null; wait "${pids[@]}" 2>/dev/null; pids=(); fi
  # bound to the link's own address: the images must not be offered on the LAN
  qemu-nbd -f raw -r -t -e 8 -b $HOST_IP -p 10809 $SYS & pids+=($!)
  qemu-nbd -f raw -r -t -e 8 -b $HOST_IP -p 10810 $VEN & pids+=($!)
  qemu-nbd -f raw    -t -e 8 -b $HOST_IP -p 10811 --cache=writeback $DATA & pids+=($!)
  qemu-nbd -f raw    -t -e 8 -b $HOST_IP -p 10812 --cache=writeback $META & pids+=($!)
  say "serving $SYS (10809), $VEN (10810), $DATA (10811), $META (10812) on $HOST_IP"
}
say "waiting for the tablet's USB network link (host MAC $HOST_MAC)"
beat=0
while :; do
  # The helper on the tablet restarts it (into fastboot) after ten minutes without a
  # command on the serial channel: this is the sign of life while a session runs.
  if [ $((SECONDS - beat)) -ge 60 ]; then
    beat=$SECONDS
    sudo -n python3 -I $W/spike-shell.py --wait 0 --timeout 10 --quiet ':' >/dev/null 2>&1
  fi
  for n in /sys/class/net/*; do
    [ "$(cat $n/address 2>/dev/null)" = $HOST_MAC ] || continue
    i=$(basename $n)
    if ! ip -4 addr show dev $i | grep -q "$HOST_IP/"; then
      # NetworkManager would take the address away again within seconds
      sudo -n nmcli device set $i managed no >/dev/null 2>&1
      sudo -n ip addr add $HOST_IP/24 dev $i && sudo -n ip link set $i up && say "$i is up as $HOST_IP" && serve
    fi
  done
  sleep 0.5
done
