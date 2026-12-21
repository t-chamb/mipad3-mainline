#!/usr/bin/env python3
"""Where and how did a transfer go wrong? Compares what was sent with what arrived.

usage: adb-corrupt-where.py SENT RECEIVED

Prints the differing byte ranges (merged when closer than 64 bytes), and for each range
whether the wrong bytes are zeros, a copy of data found elsewhere in SENT (with the
distance: a stale or reordered buffer shows up as a copy from earlier or later in the
stream), or something else.
"""
import sys

sent = open(sys.argv[1], 'rb').read()
got = open(sys.argv[2], 'rb').read()
print(f"sizes: sent {len(sent)}, received {len(got)}")
n = min(len(sent), len(got))
ranges = []
i = 0
CH = 1 << 16
while i < n:
    j = min(i + CH, n)
    if sent[i:j] != got[i:j]:
        k = i
        while k < j:
            if sent[k] != got[k]:
                s = k
                while k < j and sent[k] != got[k]:
                    k += 1
                if ranges and s - ranges[-1][1] < 64:
                    ranges[-1][1] = k
                else:
                    ranges.append([s, k])
            else:
                k += 1
    i = j
print(f"{len(ranges)} differing range(s)")
for s, e in ranges[:20]:
    bad = got[s:e]
    what = 'other'
    if bad.count(0) == len(bad):
        what = 'zeros'
    else:
        probe = got[s:s + min(64, e - s)]
        at = sent.find(probe)
        if at >= 0:
            what = f"copy of SENT at {at} (distance {at - s:+d} bytes)"
    print(f"  bytes {s}..{e} ({e - s} long, offset in 64 KiB block {s % 65536}): {what}")
