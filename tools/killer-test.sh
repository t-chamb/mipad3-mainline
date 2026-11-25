#!/bin/bash
# Send the datagram that the tablet's USB receiver cannot take (system.img.raw at
# 1450424088, 1448 bytes, three quarters of them 0xCC) N times as lone NTBs and count the
# NCM framing errors the gadget logs. usage: killer-test.sh [N] [OFFSET]
W=/mnt/aosp/tmp/work
IMG=${IMG:-/mnt/aosp/lineage-24.0/out/target/product/cappu_ml/system.img.raw}
N=${1:-5}; OFF=${2:-1450424088}
errs() { sudo -n python3 -I -u $W/spike-shell.py --wait 10 --timeout 20 'echo ERRS=$(dmesg | grep -c -e "Bad block" -e "NTH SIGN" -e "Wrong NTB" -e "OUT size")' 2>&1 | grep -a -o '^ERRS=[0-9]*' | tail -1 | cut -d= -f2; }
a=$(errs)
for i in $(seq 1 $N); do python3 $W/ncm-replay.py $IMG $OFF 1448 0 0.3 >/dev/null; sleep 1.2; python3 $W/ncm-burst.py 24 1; sleep 0.3; done
b=$(errs)
echo "$N sends: $((b-a)) error lines"
