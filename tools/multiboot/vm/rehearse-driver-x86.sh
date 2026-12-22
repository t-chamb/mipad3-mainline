#!/bin/bash
# The conversion as it will be run on the tablet: the guest sits in the helper's rescue
# shell and multiboot-convert.py drives it over a serial port, stage by stage.
set -u
M=/mnt/aosp/tmp/work/multiboot; V=$M/vm; R=$V/x86
D="python3 $M/multiboot-convert.py --socket $R/shell.sock --gpt $M/gpt-new-12g --keep-mib 12288 --log $R/driver.log"
cd $V
bash run-x86.sh disk > /dev/null 2>&1
CONF=$V/rescue.conf bash run-x86.sh initrd > /dev/null
echo "== fill"; TIMEOUT=600 bash run-x86.sh fill 2>&1 | grep -E 'REHEARSE|FAIL'
: > $R/driver.log
echo "== rescue boot"
TIMEOUT=1500 bash run-x86.sh boot rescue > $R/boot-rescue.summary 2>&1 &
for i in $(seq 100); do grep -q 'rescue: shell' $R/boot-rescue.log 2>/dev/null && break; sleep 0.5; done
sleep 2
for st in status check gpt shrink gpt lvm status; do
  echo "== driver: $st"; $D $st > $R/driver-$st.out 2>&1; echo "   exit $?"; grep -E '^STOP|^==|as expected|MiB ->|gptwrite: (STOP|[0-9]+ entries|written|the kernel)' $R/driver-$st.out | sed 's/^/   /'
done
echo 'poweroff -f' | timeout 5 socat - UNIX-CONNECT:$R/shell.sock > /dev/null 2>&1
wait
echo "== verify"; TIMEOUT=600 bash run-x86.sh verify 2>&1 | grep -E 'REHEARSE|FAIL|los24|linux_root'
CONF=$V/menu.conf bash run-x86.sh initrd > /dev/null
echo "== boot android"; TIMEOUT=120 bash run-x86.sh boot android 2>&1 | grep -E 'lvm: |FAKEINIT dm|FAKEINIT DONE'
echo "== boot linux"; TIMEOUT=120 bash run-x86.sh boot linux down ret 2>&1 | grep -E 'linux: |FAKEINIT'
