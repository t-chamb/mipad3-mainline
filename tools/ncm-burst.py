#!/usr/bin/env python3
"""Send bursts of UDP datagrams to the tablet so that cdc_ncm packs each burst into one
NTB: usage ncm-burst.py SIZE[,SIZE...] [COUNT]. Sizes are UDP payload bytes (frame = +42)."""
import socket, sys, time
sizes = [int(x) for x in sys.argv[1].split(',')]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 1
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
dst = ('10.77.0.2', 9)
bufs = [bytes([0xa0 + i]) * n for i, n in enumerate(sizes)]
for _ in range(count):
    for b in bufs:
        s.sendto(b, dst)
    time.sleep(0.05)
