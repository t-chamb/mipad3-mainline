#!/usr/bin/env python3
"""Talk to the MediaTek preloader's download protocol while it passes by on USB: the
start sequence, then 32-bit reads (0xd1) and, with --write, 32-bit writes (0xd4).
For looking at (and repairing) controller registers of a tablet that does not get past
its bootloader. Needs root for the tty.

usage: preloader-peek.py [--write ADDR=VALUE ...] ADDR[:COUNT] ...
"""
import glob, os, select, struct, sys, termios, time

def tty():
    for dev in glob.glob('/sys/class/tty/ttyACM*'):
        try:
            usb = os.path.realpath(dev + '/device/..')
            if open(usb + '/idVendor').read().strip() == '0e8d' and open(usb + '/idProduct').read().strip() == '2000':
                return '/dev/' + os.path.basename(dev)
        except OSError:
            pass
    return None

def rd(fd, n, t=1.0):
    out = b''; end = time.time() + t
    while len(out) < n and time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            c = os.read(fd, n - len(out))
            if not c: break
            out += c
    return out

def echo(fd, data):
    os.write(fd, data); got = rd(fd, len(data))
    if got != data: raise RuntimeError('sent %s, echoed %s' % (data.hex(), got.hex()))

writes = []; reads = []; a = sys.argv[1:]
while a:
    x = a.pop(0)
    if x == '--write':
        k, v = a.pop(0).split('='); writes.append((int(k, 0), int(v, 0)))
    else:
        p = x.split(':'); reads.append((int(p[0], 0), int(p[1], 0) if len(p) > 1 else 1))

deadline = time.time() + 120
while time.time() < deadline:
    dev = tty()
    if not dev: time.sleep(0.01); continue
    try:
        fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        at = termios.tcgetattr(fd); at[0] = at[1] = at[3] = 0; at[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        termios.tcsetattr(fd, termios.TCSANOW, at)
    except OSError as e:
        time.sleep(0.05); continue
    try:
        # already in download mode from an earlier call? then a read of the chip code
        # register answers at once
        rd(fd, 256, 0.2)
        os.write(fd, b'\xd1'); c = rd(fd, 1, 0.3)
        incmd = c == b'\xd1'
        if incmd:
            echo(fd, struct.pack('>I', 0x10206000)); echo(fd, struct.pack('>I', 1)); rd(fd, 8, 0.5)
        # the preloader sends "READY" until it sees the start sequence
        ok = incmd; end = time.time() + 3
        while time.time() < end and not ok:
            os.write(fd, b'\xa0'); c = rd(fd, 64, 0.05)
            if c.endswith(b'\x5f'): ok = True
        if not ok: raise RuntimeError('no answer to the start byte (last bytes %r)' % c)
        for s, e in (() if incmd else ((0x0a, 0xf5), (0x50, 0xaf), (0x05, 0xfa))):
            os.write(fd, bytes([s])); c = rd(fd, 1)
            if c != bytes([e]): raise RuntimeError('start sequence: sent %02x, got %s' % (s, c.hex()))
        print('preloader in download mode on', dev)
        for addr, val in writes:
            echo(fd, b'\xd4'); echo(fd, struct.pack('>I', addr)); echo(fd, struct.pack('>I', 1))
            st = rd(fd, 2); 
            if st != b'\x00\x00': raise RuntimeError('write32 %#x refused, status %s' % (addr, st.hex()))
            echo(fd, struct.pack('>I', val)); st = rd(fd, 2)
            print('write32 %#010x = %#010x  status %s' % (addr, val, st.hex()))
        for addr, n in reads:
            echo(fd, b'\xd1'); echo(fd, struct.pack('>I', addr)); echo(fd, struct.pack('>I', n))
            st = rd(fd, 2)
            if st != b'\x00\x00': raise RuntimeError('read32 %#x refused, status %s' % (addr, st.hex()))
            data = rd(fd, 4 * n, 2.0 + n / 2000.0); st = rd(fd, 2)
            if n > 64:
                raw = b''.join(struct.pack('<I', struct.unpack('>I', data[4*i:4*i+4])[0]) for i in range(len(data) // 4))
                open('/tmp/preloader-dump-%08x.bin' % addr, 'wb').write(raw)
                print('read32  %#010x: %d of %d words to /tmp/preloader-dump-%08x.bin, status %s' % (addr, len(data) // 4, n, addr, st.hex()))
                continue
            for i in range(len(data) // 4):
                print('read32  %#010x = %#010x' % (addr + 4 * i, struct.unpack('>I', data[4*i:4*i+4])[0]))
        sys.exit(0)
    except (OSError, RuntimeError) as e:
        print('%s: %s' % (dev, e)); sys.exit(1)
    finally:
        try: os.close(fd)
        except OSError: pass
print('no preloader within 120 s'); sys.exit(2)
