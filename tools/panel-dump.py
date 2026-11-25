#!/usr/bin/env python3
"""Dump the NT35523's registers through the panel driver's raw DCS attribute: the standard
status registers, then registers 0xb0-0xff of each manufacturer page.
usage: panel-dump.py OUTFILE [PAGES]      (needs the spike shell; run with sudo)"""
import subprocess, sys, re
out = sys.argv[1]
pages = [int(x) for x in sys.argv[2].split(',')] if len(sys.argv) > 2 else list(range(8))
A = '/sys/bus/mipi-dsi/devices/1401b000.dsi.0/dcs'
SH = ['python3', '-I', '-u', '/mnt/aosp/tmp/work/spike-shell.py', '--wait', '20', '--timeout', '120']

def run(cmds):
    r = subprocess.run(SH + cmds, capture_output=True, text=True).stdout
    return r

def reads(regs, n):
    # one shell line: straight-line commands only (toybox sh loops hang)
    line = '; '.join('echo "r %02x %d" > %s; echo "R%02x=$(cat %s)"' % (r, n, A, r, A) for r in regs)
    txt = run([line])
    return dict(re.findall(r'^R([0-9a-f]{2})=(.*)$', txt, re.M))

res = {}
std = reads([0x04, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x52, 0x54, 0x56, 0xda, 0xdb, 0xdc], 4)
res['std'] = std
for p in pages:
    run(['echo "w f0 55 aa 52 08 %02x" > %s' % (p, A)])
    d = {}
    for lo in range(0xb0, 0x100, 0x28):
        d.update(reads(list(range(lo, min(lo + 0x28, 0x100))), 4))
    res['page%d' % p] = d
run(['echo "w f0 55 aa 52 00 00" > %s' % A])
with open(out, 'w') as f:
    for k in res:
        for r in sorted(res[k]):
            f.write('%s %s %s\n' % (k, r, res[k][r]))
print(sum(len(v) for v in res.values()), 'registers read to', out)
