#!/system/bin/sh
# Runs on the tablet (root): keeps a trace of GPU scheduling and fences going, and when
# the compositor stops answering three checks in a row, saves what is needed to see
# which fence everybody is waiting for and who was supposed to signal it (kernel side
# through stallcap.sh, whose directory is named in stallcap-dir). Then stops, leaving
# the system as it is.
OUT=/data/local/tmp/hang-$(date +%Y%m%d-%H%M%S)
T=/sys/kernel/tracing
S=/data/local/tmp
# SETUP=0: somebody else (a job test) already set the trace up
[ "$SETUP" = 0 ] || sh $S/gputrace-setup.sh 16384 lean
bad=0
while :; do
  sleep 8
  if timeout 10 dumpsys SurfaceFlinger --list >/dev/null 2>&1; then bad=0; continue; fi
  bad=$((bad + 1))
  [ $bad -lt 3 ] && continue
  sh $S/stallcap.sh begin "compositor not answering"
  mkdir -p $OUT; cd $OUT
  date > when; cat /proc/uptime >> when
  cat /sys/kernel/debug/dma_buf/bufinfo > dma_buf-bufinfo.txt 2>&1
  for d in /sys/kernel/debug/dri/*; do cat $d/state > drm-state-$(basename $d).txt 2>/dev/null; done
  G=/sys/bus/platform/devices/13000000.gpu/power
  echo "gpu $(cat $G/runtime_status) usage $(cat $G/runtime_usage 2>/dev/null) active_kids $(cat $G/runtime_active_kids 2>/dev/null)" > gpu-power.txt
  ps -A -o PID,PPID,S,ETIME,NAME > ps.txt
  for n in surfaceflinger system_server com.android.systemui; do p=$(pidof $n | cut -d" " -f1); [ -n "$p" ] && timeout 30 debuggerd -b $p > bt-$n.txt 2>&1; done
  for p in $(ps -A -o PID,NAME | grep -e composer -e hwc | cut -c1-6); do timeout 30 debuggerd -b $p > bt-composer-$p.txt 2>&1; done
  cat $S/stall-current > stallcap-dir 2>/dev/null
  sh $S/stallcap.sh end "compositor not answering"
  echo done > complete
  exit 0
done
