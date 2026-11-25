#!/bin/bash
# What the GPU does per frame: trace the DRM scheduler while Settings scrolls and print
# the jobs of a few consecutive frames (queue, type, when they ran and finished).
# Fence contexts are per queue; the geometry queue is the one with half as many jobs
# (each render submits a geometry job, a partial-render fragment job and the fragment
# job). Root adb over the USB network link.
# usage: android-gpu-jobs.sh [LABEL]
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; L=${1:-run}; OUT=${OUT:-/mnt/aosp/logs/bench}; mkdir -p $OUT
timeout 150 $A shell 'SWX='${SWX:-760}'; T=/sys/kernel/tracing; [ -d $T/events ] || mount -t tracefs tracefs $T; echo 0 > $T/tracing_on; echo > $T/trace; echo 16384 > $T/buffer_size_kb; echo 1 > $T/events/gpu_scheduler/enable; input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; am force-stop com.android.settings; am start -W -a android.settings.SETTINGS >/dev/null 2>&1; sleep 4; input swipe ${SWX:-760} 1400 ${SWX:-760} 900 500; input swipe ${SWX:-760} 900 ${SWX:-760} 1400 500; sleep 1; dumpsys gfxinfo com.android.settings reset >/dev/null; echo 1 > $T/tracing_on; input swipe ${SWX:-760} 1400 ${SWX:-760} 900 1500; input swipe ${SWX:-760} 900 ${SWX:-760} 1400 1500; echo 0 > $T/tracing_on; echo 0 > $T/events/gpu_scheduler/enable; echo "frames $(dumpsys gfxinfo com.android.settings | grep "Total frames rendered" | tr -dc 0-9)"; input keyevent KEYCODE_HOME; grep -v "^#" $T/trace > /data/local/tmp/sched.txt'
$A pull /data/local/tmp/sched.txt $OUT/gpu-sched-$L.txt >/dev/null 2>&1
python3 - $OUT/gpu-sched-$L.txt <<'PY'
import re, sys, collections
q = {}; run = {}; done = {}; own = {}
for line in open(sys.argv[1], errors='replace'):
    m = re.match(r'\s*(.+?)-(\d+)\s+\[\d+\]\s+\S+\s+([\d.]+): (\w+): (.*)', line)
    if not m:
        continue
    comm, pid, ts, name, rest = m.groups()
    f = re.search(r'fence=(\d+):(\d+)', rest)
    if not f:
        continue
    k = (f.group(1), int(f.group(2))); ts = float(ts)
    if name == 'drm_sched_job_queue':
        q[k] = ts; own[k] = comm
    elif name == 'drm_sched_job_run':
        run[k] = ts
    elif name == 'drm_sched_job_done':
        done[k] = ts
app = [k for k in q if own[k].startswith('com.andro')]
per = collections.Counter(k[0] for k in app)
if len(per) < 2:
    sys.exit('too few jobs traced')
(frag, nf), (geom, ng) = per.most_common(2)
span = max(q[k] for k in app) - min(q[k] for k in app)
print('%.2f s traced: %d geometry jobs, %d fragment-queue jobs' % (span, ng, nf))
t0 = sorted(q[k] for k in app)[len(app) // 2]
last = t0
print('  queued   type    done    since the previous completion')
for k in sorted((k for k in app if t0 <= q[k] < t0 + 0.16), key=lambda k: (done.get(k, 9e9), q[k])):
    d = done.get(k)
    if d is None:
        continue
    print('%8.1f   %-5s %7.1f   %6.1f ms' % ((q[k] - t0) * 1000, 'GEOM' if k[0] == geom else 'FRAG', (d - t0) * 1000, (d - last) * 1000))
    last = d
PY
