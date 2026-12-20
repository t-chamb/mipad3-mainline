#!/usr/bin/env python3
"""Check c2dec output (F/S lines) against a reference MD5 list (one per line, display
order). Without seeks the output must equal the reference. Each segment (start, or
after a seek) must be a contiguous run of the reference: its first frame is looked up
and every following frame must match in order. Prints one summary line.
usage: cmpmd5.py C2DEC_OUTPUT REF.md5s [--from-key N] [--allow-prefix]"""
import sys
out, refp = sys.argv[1], sys.argv[2]
ref = [l.strip() for l in open(refp) if l.strip()]
segs, cur = [], []
for l in open(out, errors='replace'):
    p = l.split()
    if not p:
        continue
    if p[0] == 'F':
        cur.append(p[3])
    elif p[0] == 'S':
        segs.append(cur); cur = []
segs.append(cur)
res, ok, total, match = [], True, 0, 0
for i, s in enumerate(segs):
    total += len(s)
    if not s:
        res.append('seg%d:empty' % i)
        if len(segs) == 1: ok = False
        continue
    try:
        j = ref.index(s[0])
    except ValueError:
        res.append('seg%d:first-frame-not-in-ref(n=%d)' % (i, len(s))); ok = False; continue
    m = sum(1 for k, h in enumerate(s) if j + k < len(ref) and ref[j + k] == h)
    match += m
    full = (i == len(segs) - 1 and j + len(s) == len(ref)) or i < len(segs) - 1
    res.append('seg%d:start=%d frames=%d match=%d%s' % (i, j, len(s), m, '' if m == len(s) else ' MISMATCH'))
    if m != len(s):
        ok = False
if len(segs) == 1 and segs[0] and (len(segs[0]) != len(ref) or ref.index(segs[0][0]) != 0) and '--allow-prefix' not in sys.argv:
    ok = False
    res.append('count %d vs ref %d' % (len(segs[0]), len(ref)))
print('%s frames=%d matched=%d ref=%d %s' % ('PASS' if ok else 'FAIL', total, match, len(ref), ' '.join(res)))
sys.exit(0 if ok else 1)
