# jobstat.py TRACE: from the ftrace text a trace-*.sh run saves (OUTDIR/trace.txt), the
# number of vblanks and, for each GPU scheduler queue, how many jobs ran, how many took
# over 2 ms, their median and the longest
import re,collections,sys
run={};q={};client={};dur=collections.defaultdict(list);vb=0;t0=t1=None
for l in open(sys.argv[1]):
    m=re.match(r'\s*(\S.*?)-(\d+)\s+\[\d+\]\s+\S+\s+([\d.]+): (\w+): (.*)',l)
    if not m: continue
    task,pid,t,ev,rest=m.groups(); t=float(t); t0=t0 or t; t1=t
    f=re.search(r'fence=(\d+):(\d+)',rest)
    if ev=='drm_vblank_event': vb+=1
    if ev=='drm_sched_job_queue': q[f.groups()]=t; client[f.group(1)]=task
    if ev=='drm_sched_job_run': run[f.groups()]=t
    if ev=='drm_sched_job_done' and f.groups() in run:
        k=f.groups(); dur[k[0]].append((t-run[k])*1e3)
print(f"{t1-t0:.1f} s recorded, {vb} vblanks")
for ctx,v in sorted(dur.items()):
    big=[d for d in v if d>2.0]; s=sorted(v)
    print(f"  {client.get(ctx,'?'):<18} queue {ctx}: {len(v):3d} jobs, {len(big):3d} over 2 ms, median of those {sorted(big)[len(big)//2] if big else 0:6.1f} ms, max {s[-1]:6.1f} ms")
