#!/usr/bin/env python3
"""How hard is a payload for the tablet's USB receiver? Sends it N times as a lone
full-size UDP datagram and reads, from usbmon, how long each of those bulk OUT transfers
took on the host: a transfer that needs link-level retries takes milliseconds instead of
tens of microseconds. Needs root (usbmon) and the cdc_ncm link up.

usage: killer-measure.py [-n N] [--hex PATTERN | --file IMG OFFSET]
"""
import argparse, os, re, socket, subprocess, sys, threading, time

ap = argparse.ArgumentParser()
ap.add_argument('-n', type=int, default=20)
ap.add_argument('--hex')
ap.add_argument('--file', nargs=2)
ap.add_argument('--label', default='')
a = ap.parse_args()
if a.hex:
    pat = bytes.fromhex(a.hex)
    data = (pat * (1448 // len(pat) + 1))[:1448]
else:
    img, off = a.file if a.file else ('/mnt/aosp/lineage-24.0/out/target/product/cappu_ml/system.img.raw', '1450424088')
    with open(img, 'rb') as f:
        f.seek(int(off)); data = f.read(1448)
payload = b'\0' * 24 + data

dev = int(open('/sys/bus/usb/devices/3-2/devnum').read())
mon = subprocess.Popen(['cat', '/sys/kernel/debug/usb/usbmon/3u'], stdout=subprocess.PIPE, text=True)
subs, lat = {}, []
def reader():
    for line in mon.stdout:
        f = line.split()
        if len(f) < 6 or not f[3].startswith('Bo:3:%03d:' % dev):
            continue
        if f[2] == 'S' and int(f[5]) >= 1700:
            subs[f[0]] = int(f[1])
        elif f[2] == 'C' and f[0] in subs:
            lat.append((int(f[1]) - subs.pop(f[0]), f[4], f[5]))
threading.Thread(target=reader, daemon=True).start()
time.sleep(0.3)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
for _ in range(a.n):
    s.sendto(payload, ('10.77.0.2', 9)); time.sleep(0.12)
    s.sendto(b'x' * 24, ('10.77.0.2', 9)); time.sleep(0.08)
time.sleep(3.5)
mon.kill()
us = sorted(x[0] for x in lat)
bad = [x for x in lat if x[1] != '0']
slow = [u for u in us if u > 1000]
if us:
    print('%-24s %2d transfers for %d datagrams: median %6d us, max %8d us, over 1 ms: %2d (%.1f ms in all), failed: %d' %
          (a.label or (a.hex or 'image')[:24], len(us), a.n, us[len(us) // 2], us[-1], len(slow), sum(slow) / 1000, len(bad)))
else:
    print('%-24s no transfers seen' % a.label)
