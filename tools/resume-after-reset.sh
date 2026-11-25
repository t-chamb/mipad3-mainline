#!/bin/bash
# After a Power-key reset the tablet sits in fastboot, with whatever image was last
# written to recovery. This waits for it there, boots that image, replaces it with the
# current spike image over the serial channel, boots that, and brings up the USB
# network link: the state the USB receive tests start from.
# usage: resume-after-reset.sh [SPIKE_IMAGE]
set -u
[ -f "$(dirname "$0")/local.env" ] && . "$(dirname "$0")/local.env"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}
W=/mnt/aosp/tmp/work
IMG=${1:-/mnt/aosp/mainline/mipad3-dts/spike/boot-spike.img}
say() { echo "$(date +%T) $*"; }
sh_spike() { sudo -n python3 -I -u $W/spike-shell.py "$@"; }
in_fastboot() { timeout 5 fastboot devices 2>/dev/null | grep -q $SER; }
wait_fastboot() { until in_fastboot; do sleep ${1:-5}; done; }

say "waiting for the tablet in fastboot"
wait_fastboot 10
say "in fastboot; booting the image in recovery"
timeout 20 fastboot -s $SER oem reboot-recovery >/dev/null 2>&1
sh_spike --wait 90 --timeout 20 'uname -r' 2>&1 | tail -1
say "uploading $(basename $IMG)"
sh_spike --wait 10 --timeout 90 --upload $IMG recovery '!cappu-helper restart || echo b > /proc/sysrq-trigger' 2>&1 | grep -E 'upload|sent' | cut -c1-150
sleep 5; wait_fastboot 3
timeout 20 fastboot -s $SER oem reboot-recovery >/dev/null 2>&1
sh_spike --wait 90 --timeout 20 'dmesg | grep -e "watchdog:" | tail -3' 2>&1 | tail -3
sh_spike --wait 10 --timeout 20 '!@gadget-net' >/dev/null 2>&1
for i in $(seq 1 40); do
  for n in /sys/class/net/*; do
    [ "$(cat $n/address 2>/dev/null)" = 02:77:00:00:00:01 ] || continue
    i=$(basename $n)
    sudo -n nmcli device set $i managed no >/dev/null 2>&1
    ip -4 addr show dev $i | grep -q 10.77.0.1/ || sudo -n ip addr add 10.77.0.1/24 dev $i
    sudo -n ip link set $i up
    sleep 2
    ping -c 2 -W 2 10.77.0.2 >/dev/null 2>&1 && { say "link up on $i, tablet answers ping"; exit 0; }
  done
  sleep 1
done
say "the network link did not come up"
exit 1
