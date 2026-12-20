#!/system/bin/sh
# Tablet side: decode every clip given with c2dec, ByteBuffer and Surface (ImageReader)
# output, default decoder (or -c NAME through $CODEC), outputs to $OUT/<mode>-<clip>.txt,
# and the kernel lines of each run (decoder, VPU, IOMMU, warnings) to <mode>-<clip>.dmesg,
# from the uptime window of the run (the ring buffer is not cleared).
# usage: [WD=dir] run-corpus.sh OUTDIR MODES CLIP...    MODES: "buf img"
cd ${WD:-/data/local/tmp/vc2b}
OUT=$1; MODES=$2; shift 2
mkdir -p $OUT
klog() { dmesg | awk -v a=$1 -v b=$2 '{ s=$0; sub(/^\[ */, "", s); split(s, x, "]"); t=x[1]+0; if (t >= a && t <= b) print }'; }
for c in "$@"; do
  b=${c##*/}
  for m in $MODES; do
    f=; [ $m = img ] && f=-i
    t0=$(cut -d' ' -f1 /proc/uptime)
    if [ -n "$CODEC" ]; then ./c2dec $f -T 8 -c $CODEC $c > $OUT/$m-$b.txt 2>&1
    else ./c2dec $f -T 8 $c > $OUT/$m-$b.txt 2>&1; fi
    t1=$(cut -d' ' -f1 /proc/uptime)
    klog $t0 $t1 | grep -i -E "vcodec|vpu|mtk-mdp|mtk-smi|iommu|m4u|larb|timeout|oops|warning|bug:" | grep -v -E "audit|servicemanager" > $OUT/$m-$b.dmesg
    echo "$m $b $(grep '^R' $OUT/$m-$b.txt | cut -c1-120) dmesg=$(wc -l < $OUT/$m-$b.dmesg)"
  done
done
