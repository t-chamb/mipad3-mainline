#!/usr/bin/env python3
"""PMIC registers (through the MT8173 PMIC wrapper, WACS2) from the preloader's download
protocol. usage: preloader-pmic.py [ADDR | ADDR=VALUE] ...   (16-bit, in order)"""
import os, subprocess, sys, re, time
T = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'preloader-peek.py')
B = 0x1000d000; CMD, RDATA, VLDCLR = B + 0xa0, B + 0xa4, B + 0xa8
def peek(*a):
    o = subprocess.run(['python3', '-I', '-u', T] + list(a), capture_output=True, text=True).stdout
    return o
def r32(addr):
    o = peek('%#x' % addr); m = re.search(r'read32\s+\S+ = (\S+)', o)
    if not m: raise SystemExit('read of %#x failed: %s' % (addr, o.strip()[-200:]))
    return int(m.group(1), 16)
def w32(addr, val):
    o = peek('--write', '%#x=%#x' % (addr, val))
    if 'write32' not in o: raise SystemExit('write of %#x failed: %s' % (addr, o.strip()[-200:]))
def state(): return (r32(RDATA) >> 16) & 7
def idle():
    for _ in range(20):
        s = state()
        if s == 0: return
        if s == 6: w32(VLDCLR, 1)
        time.sleep(0.02)
    raise SystemExit('PMIC wrapper not idle (state %d)' % state())
for x in sys.argv[1:]:
    if '=' in x:
        a, v = (int(t, 0) for t in x.split('=')); idle()
        w32(CMD, (1 << 31) | ((a >> 1) << 16) | (v & 0xffff)); time.sleep(0.02); idle()
        print('pmic %#06x <- %#06x' % (a, v))
    else:
        a = int(x, 0); idle(); w32(CMD, (a >> 1) << 16)
        for _ in range(20):
            v = r32(RDATA)
            if (v >> 16) & 7 == 6: break
            time.sleep(0.02)
        else: raise SystemExit('no read data (state %d)' % ((v >> 16) & 7))
        w32(VLDCLR, 1); print('pmic %#06x = %#06x' % (a, v & 0xffff))
