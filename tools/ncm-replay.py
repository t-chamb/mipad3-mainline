#!/usr/bin/env python3
"""Replay a region of a file to the tablet as lone full-size UDP datagrams (content at the
frame offset a TCP segment with timestamps would have). usage: ncm-replay.py FILE OFFSET LENGTH [SHIFT] [GAP_S]"""
import socket, sys, time
f, off, ln = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
shift = int(sys.argv[4]) if len(sys.argv) > 4 else 0
gap = float(sys.argv[5]) if len(sys.argv) > 5 else 0.004
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
dst = ('10.77.0.2', 9)
with open(f, 'rb') as fh:
    fh.seek(off + shift)
    data = fh.read(ln)
n = 0
for i in range(0, len(data) - 1447, 1448):
    try:
        s.sendto(b'\0' * 24 + data[i:i + 1448], dst)
    except OSError:
        pass
    n += 1
    time.sleep(gap)
print(n, 'datagrams')
