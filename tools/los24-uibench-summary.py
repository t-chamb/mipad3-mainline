#!/usr/bin/env python3
"""Summarize los24-uibench.sh runs: the median of the rounds per scenario, side by side.
usage: los24-uibench-summary.py DIR [DIR...]"""
import glob, os, re, statistics, sys

SCEN = ['settings', 'drawer', 'shade', 'recents']


def hist(text, name):
    m = re.search(name + r' histogram is as below:\n(.*)\n', text)
    if not m:
        return {}
    return {int(k): int(v) for k, v in re.findall(r'(\d+)ms=(\d+)', m.group(1))}


def kv(text, key):
    m = re.search(r'^' + key + r' = ([\d.]+)', text, re.M)
    return float(m.group(1)) if m else None


def ts(path):
    t = open(path).read()
    p2p = hist(t, 'presentToPresent')
    anim = {k: v for k, v in p2p.items() if k <= 150}
    n = sum(anim.values())
    vals = sorted(k for k, v in anim.items() for _ in range(v))
    return {
        'frames': kv(t, 'totalFrames'),
        'client': kv(t, 'clientCompositionFrames'),
        'reused': kv(t, 'clientCompositionReusedFrames'),
        're_ms': kv(t, 'averageRenderEngineTiming'),
        'p2p_16': (anim.get(16, 0) + anim.get(17, 0)) / n * 100 if n else None,
        'p2p_med': vals[len(vals) // 2] if vals else None,
        'fps': 1000 * n / sum(vals) if vals else None,
        'tl_jank': (kv(t, 'jankyFrames') or 0) / kv(t, 'totalTimelineFrames') * 100 if kv(t, 'totalTimelineFrames') else None,
    }


def gfx(path):
    t = open(path).read()
    g = {}
    m = re.search(r'Janky frames: \d+ \(([\d.]+)%\)', t)
    g['janky'] = float(m.group(1)) if m else None
    for p in ('50', '90', '99'):
        m = re.search(p + r'th percentile: (\d+)ms', t)
        g['p' + p] = int(m.group(1)) if m else None
    m = re.search(r'Total frames rendered: (\d+)', t)
    g['rendered'] = int(m.group(1)) if m else None
    return g


def med(xs):
    xs = [x for x in xs if x is not None]
    return statistics.median(xs) if xs else None


def load(d):
    out = {}
    for s in SCEN:
        rounds = []
        for f in sorted(glob.glob(f'{d}/ts-{s}-*.txt')):
            i = f.rsplit('-', 1)[1].split('.')[0]
            r = ts(f)
            g = f'{d}/gfx-{s}-{i}.txt'
            if os.path.exists(g):
                r.update(gfx(g))
            rounds.append(r)
        out[s] = {k: med([r.get(k) for r in rounds]) for k in (rounds[0] if rounds else {})}
        out[s]['n'] = len(rounds)
    cs = {}
    if os.path.exists(f'{d}/coldstart.txt'):
        for line in open(f'{d}/coldstart.txt'):
            m = re.match(r'(\S+) \d+ TotalTime: (\d+)', line)
            if m:
                cs.setdefault(m.group(1).split('/')[0], []).append(int(m.group(2)))
    out['cold'] = {k: statistics.median(v) for k, v in cs.items()}
    return out


def fmt(v, nd=1):
    return '-' if v is None else (f'{v:.{nd}f}' if isinstance(v, float) else str(v))


KEYS = [('fps', 'present fps (animating)'), ('p2p_16', '% intervals at 1 vsync'), ('p2p_med', 'median interval ms'),
        ('client', 'GPU-composed frames'), ('reused', 'client target reused'), ('frames', 'SF frames'),
        ('re_ms', 'RenderEngine avg ms'), ('tl_jank', 'timeline janky %'), ('janky', 'app janky %'),
        ('p50', 'app p50 ms'), ('p90', 'app p90 ms'), ('p99', 'app p99 ms'), ('rendered', 'app frames')]

ds = sys.argv[1:]
data = [load(d) for d in ds]
for s in SCEN:
    print(f'\n== {s} (rounds: {", ".join(str(x[s]["n"]) for x in data)})')
    for k, name in KEYS:
        print(f'  {name:26s} ' + '  '.join(f'{fmt(x[s].get(k)):>8s}' for x in data))
print('\n== cold start TotalTime ms (median of 3)')
for app in sorted(set().union(*[x['cold'].keys() for x in data])):
    print(f'  {app:26s} ' + '  '.join(f'{fmt(x["cold"].get(app)):>8s}' for x in data))
for d in ds:
    p = f'{d}/placement.txt'
    if os.path.exists(p):
        print(f'\n== {os.path.basename(d)} placement\n' + open(p).read().strip())
