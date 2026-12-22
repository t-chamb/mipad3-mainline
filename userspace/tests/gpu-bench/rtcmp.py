#!/usr/bin/env python3
"""rtcmp.py DIR_A DIR_B [--exact-only]: compare two rendertest output directories pixel by pixel."""
import os, sys
a, b = sys.argv[1], sys.argv[2]
W = 256
bad = 0
for f in sorted(os.listdir(a)):
    if not f.endswith('.rgba'):
        continue
    pa, pb = os.path.join(a, f), os.path.join(b, f)
    if not os.path.exists(pb):
        print(f"{f[:-5]:34s} missing in {b}"); bad += 1; continue
    da, db = open(pa, 'rb').read(), open(pb, 'rb').read()
    if da == db:
        print(f"{f[:-5]:34s} identical"); continue
    n = 0; first = None; maxd = 0
    for i in range(0, len(da), 4):
        if da[i:i+4] != db[i:i+4]:
            n += 1
            maxd = max(maxd, max(abs(da[i+k] - db[i+k]) for k in range(4)))
            if first is None:
                first = (i // 4 % W, i // 4 // W, tuple(da[i:i+4]), tuple(db[i:i+4]))
    bad += 1
    print(f"{f[:-5]:34s} DIFFERENT: {n} pixels, largest channel difference {maxd}, first at {first}")
sys.exit(1 if bad else 0)
