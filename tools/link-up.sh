#!/bin/bash
# Host side of the tablet's USB network link: address on the cdc_ncm interface, kept out
# of NetworkManager's hands. With "reset" first, makes the host enumerate the tablet
# again (after an experiment that cut the link and was reverted on the tablet).
[ "${1:-}" = reset ] && { P=/sys/bus/usb/devices/usb3/3-0:1.0/usb3-port2; echo 1 | sudo -n tee $P/disable >/dev/null; sleep 2; echo 0 | sudo -n tee $P/disable >/dev/null; sleep 6; }
for t in $(seq 1 20); do
  for n in /sys/class/net/*; do
    [ "$(cat $n/address 2>/dev/null)" = 02:77:00:00:00:01 ] || continue
    i=$(basename $n)
    sudo -n nmcli device set $i managed no >/dev/null 2>&1
    ip -4 addr show dev $i | grep -q 10.77.0.1/ || sudo -n ip addr add 10.77.0.1/24 dev $i
    sudo -n ip link set $i up; sleep 1
    ping -c 1 -W 2 10.77.0.2 >/dev/null 2>&1 && { echo "link up on $i"; exit 0; }
  done
  sleep 1
done
echo "no link"; exit 1
