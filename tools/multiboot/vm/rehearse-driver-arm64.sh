#!/bin/bash
# The whole conversion in the arm64 guest, with the tablet's binaries.
set -u
M=/mnt/aosp/tmp/work/multiboot; V=$M/vm; R=$V/arm64
D="python3 $M/multiboot-convert.py --socket $R/shell.sock --gpt $M/gpt-new-12g --keep-mib 12288 --no-discard --log $R/driver.log"
cd $V
bash run-arm64.sh disk > /dev/null 2>&1
CONF=$V/rescue-arm64.conf bash run-arm64.sh initrd
: > $R/driver.log
rm -f $R/boot-rescue.log
TIMEOUT=5400 bash run-arm64.sh boot rescue > $R/boot-rescue.summary 2>&1 &
for i in $(seq 240); do grep -q 'serve: .* open' $R/boot-rescue.log 2>/dev/null && break; sleep 1; done
sleep 4
echo "== fill"; python3 $V/rehearse-arm64.py fill
for st in status check gpt shrink gpt lvm status; do
  echo "== driver: $st"; $D $st > $R/driver-$st.out 2>&1; echo "   exit $?"; grep -E '^STOP|^==|as expected|MiB ->|no discard|gptwrite: (STOP|[0-9]+ entries|written|the kernel)' $R/driver-$st.out | sed 's/^/   /'
done
echo "== driver: map"; $D --map-out $R/volumes.map map > $R/driver-map.out 2>&1; echo "   exit $?"; cat $R/volumes.map
echo "== verify"; python3 $V/rehearse-arm64.py verify
python3 $V/rehearse-arm64.py off
wait
sed 's/^menu 3 rescue/menu 3 android/' $V/rescue-arm64.conf > $V/menu-arm64.conf
CONF=$V/menu-arm64.conf bash run-arm64.sh initrd > /dev/null
echo "== boot android"; TIMEOUT=300 bash run-arm64.sh boot android 2>&1 | grep -E 'lvm: |FAKEINIT dm|FAKEINIT DONE|android:'
sed 's/^menu 3 rescue/menu 3 linux/' $V/rescue-arm64.conf > $V/menu-linux-arm64.conf
CONF=$V/menu-linux-arm64.conf bash run-arm64.sh initrd > /dev/null
echo "== boot linux"; TIMEOUT=300 bash run-arm64.sh boot linux 2>&1 | grep -E 'linux: |FAKEINIT'
