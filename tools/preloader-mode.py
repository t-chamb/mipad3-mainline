#!/usr/bin/env python3
"""Ask the MediaTek preloader for a boot mode while it passes by on USB.

At every start the preloader shows up for about two seconds as 0e8d:2000 with a serial
port and sends "READY". An eight-byte mode name sent back in that window makes it hand
that mode to the bootloader; it answers with the name reversed. "FASTBOOT" is the way
out of a restart loop when nobody is there to hold Volume-Down. Needs root for the tty.

usage: preloader-mode.py [MODE] [SECONDS]     (default FASTBOOT, 120 s)
"""
import glob
import os
import select
import sys
import termios
import time

mode = (sys.argv[1] if len(sys.argv) > 1 else 'FASTBOOT').encode()[:8]
deadline = time.time() + (int(sys.argv[2]) if len(sys.argv) > 2 else 120)


def preloader_tty():
    for dev in glob.glob('/sys/class/tty/ttyACM*'):
        try:
            usb = os.path.realpath(dev + '/device/..')
            if open(usb + '/idVendor').read().strip() == '0e8d' and \
               open(usb + '/idProduct').read().strip() == '2000':
                return '/dev/' + os.path.basename(dev)
        except OSError:
            pass
    return None


while time.time() < deadline:
    dev = preloader_tty()
    if not dev:
        time.sleep(0.01)
        continue
    try:
        fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attr = termios.tcgetattr(fd)
        attr[0] = attr[1] = attr[3] = 0
        attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        termios.tcsetattr(fd, termios.TCSANOW, attr)
    except OSError as e:
        print('%s: %s' % (dev, e))
        time.sleep(0.05)
        continue
    got = b''
    sent = False
    end = time.time() + 3
    try:
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                chunk = os.read(fd, 64)
                if not chunk:
                    break
                got += chunk
            if not sent and b'READY' in got:
                os.write(fd, mode)
                sent = True
                got = b''
            if sent and mode[::-1] in got:
                print('preloader took %s (answer %r)' % (mode.decode(), got))
                sys.exit(0)
    except OSError as e:
        print('lost %s: %s' % (dev, e))
    os.close(fd) if fd else None
    print('pass on %s: sent=%s, received %r' % (dev, sent, got[:40]))
    time.sleep(0.5)
print('no answer to %s' % mode.decode())
sys.exit(1)
