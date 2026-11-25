#!/usr/bin/env python3
"""Drive Android's UI over adb without looking at it: dump the view hierarchy with
uiautomator, print the visible texts, and tap the first node whose text or description
matches one of the given words.

usage: android-ui.py [--addr HOST:PORT] show
       android-ui.py [--addr HOST:PORT] tap WORD [WORD...]
Exit status 1 if nothing matched.
"""
import argparse
import re
import subprocess
import sys
import xml.etree.ElementTree as ET


def adb(addr, *args, timeout=40):
    return subprocess.run(['adb', '-s', addr, *args], capture_output=True, text=True, timeout=timeout).stdout


def nodes(addr):
    adb(addr, 'shell', 'uiautomator', 'dump', '/data/local/tmp/ui.xml')
    xml = adb(addr, 'shell', 'cat', '/data/local/tmp/ui.xml')
    out = []
    try:
        root = ET.fromstring(xml)
    except ET.ParseError:
        return out
    for n in root.iter('node'):
        label = n.get('text') or n.get('content-desc') or ''
        m = re.match(r'\[(\d+),(\d+)\]\[(\d+),(\d+)\]', n.get('bounds', ''))
        if label and m:
            x1, y1, x2, y2 = map(int, m.groups())
            out.append((label, (x1 + x2) // 2, (y1 + y2) // 2, n.get('clickable') == 'true', n.get('package')))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--addr', default='10.77.0.2:5555')
    ap.add_argument('cmd', choices=['show', 'tap'])
    ap.add_argument('words', nargs='*')
    a = ap.parse_args()
    ns = nodes(a.addr)
    if a.cmd == 'show':
        for label, x, y, click, pkg in ns:
            print('%-5s %4d,%-4d %s' % ('tap' if click else '', x, y, label[:70]))
        return 0 if ns else 1
    for w in a.words:
        for label, x, y, click, pkg in ns:
            if label.strip().lower() == w.lower():
                adb(a.addr, 'shell', 'input', 'tap', str(x), str(y))
                print('tapped "%s" at %d,%d' % (label, x, y))
                return 0
    print('none of %s among: %s' % (a.words, ', '.join(n[0][:20] for n in ns)[:300]))
    return 1


if __name__ == '__main__':
    sys.exit(main())
