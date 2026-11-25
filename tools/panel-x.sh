#!/bin/bash
# Panel experiments from the host: run a list of steps on the tablet's panel through the
# driver's bring-up attributes (dcs, rst) and print what the panel reports.
#   steps: rst0|rst1  ms:N  w:"hex bytes"  init  rd (prints 0a, 0f, page-0 b7, 52)
W=/mnt/aosp/tmp/work; P=/sys/bus/mipi-dsi/devices/1401b000.dsi.0
line="echo 1 > /proc/sys/kernel/printk"
for st in "$@"; do
  case "$st" in
    rst0|rst1) line="$line; echo ${st#rst} > $P/rst";;
    ms:*) line="$line; usleep $(( ${st#ms:} * 1000 ))";;
    w:*) line="$line; echo 'w ${st#w:}' > $P/dcs";;
    init) for c in "11" "ms:120" "f0 55 aa 52 08 05" "ce f0 1f" "f0 55 aa 52 08 01" "ce 06" "d7 00 2f" "51 ff" "55 02" "53 24" "29" "f0 55 aa 52 00 00"; do
            case "$c" in ms:*) line="$line; usleep 120000";; *) line="$line; echo 'w $c' > $P/dcs";; esac; done;;
    rd) line="$line; echo 'r 0a 1' > $P/dcs; echo RD 0a=\$(cat $P/dcs); echo 'r 0f 1' > $P/dcs; echo RD 0f=\$(cat $P/dcs); echo 'w f0 55 aa 52 08 00' > $P/dcs; echo 'r b7 1' > $P/dcs; echo RD b7=\$(cat $P/dcs); echo 'w f0 55 aa 52 00 00' > $P/dcs; echo 'r 52 1' > $P/dcs; echo RD 52=\$(cat $P/dcs)";;
  esac
done
sudo -n python3 -I -u $W/spike-shell.py --wait 20 --timeout 120 "$line" 2>&1 | grep -a '^RD' | sed 's/^RD //' | paste -sd' ' | sed 's/ 0a=/\n0a=/g'
