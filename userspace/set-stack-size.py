#!/usr/bin/env python3
"""Set the size in an aarch64 ELF program's PT_GNU_STACK header. musl takes it as the
default stack size of new threads (128 KiB otherwise, at most 8 MiB), and Mesa's zink
on the PowerVR driver overflows 128 KiB in a worker thread: a segmentation fault right
after the first GL calls.

usage: set-stack-size.py FILE [BYTES]      (default 8 MiB; the file is changed in place)
"""
import struct
import sys

path = sys.argv[1]
size = int(sys.argv[2], 0) if len(sys.argv) > 2 else 8 << 20
data = bytearray(open(path, 'rb').read())
assert data[:4] == b'\x7fELF' and data[4] == 2 and data[5] == 1, 'not a little-endian ELF64'
phoff, = struct.unpack_from('<Q', data, 0x20)
phentsize, phnum = struct.unpack_from('<HH', data, 0x36)
for i in range(phnum):
    off = phoff + i * phentsize
    if struct.unpack_from('<I', data, off)[0] == 0x6474e551:        # PT_GNU_STACK
        old, = struct.unpack_from('<Q', data, off + 0x28)           # p_memsz
        struct.pack_into('<Q', data, off + 0x28, size)
        open(path, 'wb').write(data)
        print(f'{path}: thread stack {old:#x} -> {size:#x}')
        break
else:
    sys.exit(f'{path}: no PT_GNU_STACK header')
