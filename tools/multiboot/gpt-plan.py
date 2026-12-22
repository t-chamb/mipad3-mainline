#!/usr/bin/env python3
"""Make the new partition table of the Mi Pad 3 for multi-boot, on the host.

Reads the saved images of the tablet's table (sectors 0-33 and the last 33 sectors),
shrinks userdata to --keep-mib and gives the space behind it to an entry that is not
needed (bk2 by default: all zeros and named by nobody), renamed. No entry is added:
the bootloader stops at a 32nd used entry. Writes two images of the same shape as the
input for "cappu-helper gptwrite", and prints the table before and after.

usage: gpt-plan.py --in DIR --out DIR --keep-mib N [--reuse bk2] [--name lvm]
       gpt-plan.py --in DIR --show
"""
import argparse, os, struct, sys, zlib

SECTOR, NENT, ESIZE, MAX_USED = 512, 128, 128, 31
MIB = 2048  # sectors


def crc(b):
    return zlib.crc32(b) & 0xffffffff


class Table:
    def __init__(self, pri, bak):
        if len(pri) != 34 * SECTOR or len(bak) != 33 * SECTOR:
            sys.exit('the images must be 34 and 33 sectors long')
        self.pmbr = pri[:SECTOR]
        self.hdr = bytearray(pri[SECTOR:2 * SECTOR])
        self.ent = bytearray(pri[2 * SECTOR:])
        bhdr, bent = bak[32 * SECTOR:], bak[:32 * SECTOR]
        for what, h, e in (('primary', self.hdr, self.ent), ('backup', bhdr, bent)):
            if h[:8] != b'EFI PART' or struct.unpack_from('<I', h, 12)[0] != 92:
                sys.exit('%s: no GPT header' % what)
            c = bytearray(h[:92]); c[16:20] = bytes(4)
            if crc(c) != struct.unpack_from('<I', h, 16)[0]:
                sys.exit('%s: header checksum wrong' % what)
            if crc(e) != struct.unpack_from('<I', h, 88)[0]:
                sys.exit('%s: entry checksum wrong' % what)
        if bent != self.ent:
            sys.exit('primary and backup entries differ')
        self.my, self.alt, self.first, self.last = struct.unpack_from('<QQQQ', self.hdr, 24)
        self.sectors = self.alt + 1
        n, s = struct.unpack_from('<II', self.hdr, 80)
        if (n, s) != (NENT, ESIZE) or self.my != 1 or struct.unpack_from('<Q', self.hdr, 72)[0] != 2:
            sys.exit('unexpected table layout')
        if struct.unpack_from('<QQ', bhdr, 24) != (self.alt, 1) or \
           struct.unpack_from('<Q', bhdr, 72)[0] != self.sectors - 33:
            sys.exit('backup header is not for this disk size')

    def entry(self, i):
        e = self.ent[i * ESIZE:(i + 1) * ESIZE]
        if e[:16] == bytes(16):
            return None
        first, last = struct.unpack_from('<QQ', e, 32)
        return {'n': i + 1, 'name': bytes(e[56:]).decode('utf-16le').rstrip('\0'),
                'first': first, 'last': last}

    def entries(self):
        return [e for e in (self.entry(i) for i in range(NENT)) if e]

    def find(self, name):
        hits = [e for e in self.entries() if e['name'] == name]
        if len(hits) != 1:
            sys.exit('%d entries named %s' % (len(hits), name))
        return hits[0]

    def set_range(self, n, first, last):
        struct.pack_into('<QQ', self.ent, (n - 1) * ESIZE + 32, first, last)

    def set_name(self, n, name):
        raw = name.encode('utf-16le')
        if len(raw) > 70:
            sys.exit('name too long')
        o = (n - 1) * ESIZE + 56
        self.ent[o:o + 72] = raw + bytes(72 - len(raw))

    def check(self):
        es = self.entries()
        if len(es) > MAX_USED:
            sys.exit('%d entries in use, the bootloader takes %d' % (len(es), MAX_USED))
        for e in es:
            if not (self.first <= e['first'] <= e['last'] <= self.last):
                sys.exit('%s is outside the usable area' % e['name'])
        s = sorted(es, key=lambda e: e['first'])
        for a, b in zip(s, s[1:]):
            if a['last'] >= b['first']:
                sys.exit('%s and %s overlap' % (a['name'], b['name']))

    def images(self):
        def header(my, alt, entries_lba):
            h = bytearray(self.hdr)
            struct.pack_into('<QQ', h, 24, my, alt)
            struct.pack_into('<Q', h, 72, entries_lba)
            struct.pack_into('<I', h, 88, crc(self.ent))
            h[16:20] = bytes(4)
            struct.pack_into('<I', h, 16, crc(h[:92]))
            return bytes(h)
        pri = self.pmbr + header(1, self.alt, 2) + bytes(self.ent)
        bak = bytes(self.ent) + header(self.alt, 1, self.sectors - 33)
        return pri, bak

    def show(self, title):
        print(title)
        for e in self.entries():
            mib = (e['last'] - e['first'] + 1) / MIB
            print('  %3d %-12s %10d - %10d %10.1f MiB' % (e['n'], e['name'], e['first'], e['last'], mib))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='src', required=True)
    ap.add_argument('--out')
    ap.add_argument('--keep-mib', type=int)
    ap.add_argument('--reuse', default='bk2')
    ap.add_argument('--name', default='lvm')
    ap.add_argument('--show', action='store_true')
    a = ap.parse_args()
    t = Table(open(os.path.join(a.src, 'pgpt-first34.bin'), 'rb').read(),
              open(os.path.join(a.src, 'sgpt-last33.bin'), 'rb').read())
    t.check()
    t.show('table now (%d sectors, %d entries in use):' % (t.sectors, len(t.entries())))
    if a.show:
        return
    if not a.out or not a.keep_mib:
        sys.exit('--out and --keep-mib are needed')
    ud = t.find('userdata')
    spare = t.find(a.reuse)
    if ud['last'] != max(e['last'] for e in t.entries()):
        sys.exit('userdata is not the last partition')
    if ud['first'] % MIB:
        sys.exit('userdata does not start on a MiB boundary')
    keep = a.keep_mib * MIB
    new_ud_last = ud['first'] + keep - 1
    pv_first = new_ud_last + 1
    pv_last = (t.last + 1) // MIB * MIB - 1      # whole MiB, below the backup table
    if pv_first + 1024 * MIB > pv_last:
        sys.exit('less than 1 GiB would be left for the volumes')
    t.set_range(ud['n'], ud['first'], new_ud_last)
    t.set_range(spare['n'], pv_first, pv_last)
    t.set_name(spare['n'], a.name)
    t.check()
    t.show('table after:')
    print('userdata: %d MiB -> %d MiB;  %s (entry %d, was %s): %d MiB' % (
        (ud['last'] - ud['first'] + 1) // MIB, a.keep_mib, a.name, spare['n'], a.reuse,
        (pv_last - pv_first + 1) // MIB))
    print('the ext4 file system of userdata must be at most %d blocks of 4096 bytes '
          'BEFORE this table is written' % (keep * SECTOR // 4096))
    pri, bak = t.images()
    os.makedirs(a.out, exist_ok=True)
    for name, data in (('pgpt-first34.bin', pri), ('sgpt-last33.bin', bak)):
        with open(os.path.join(a.out, name), 'wb') as f:
            f.write(data)
    Table(pri, bak).check()                      # what was written parses again
    print('written to %s' % a.out)


if __name__ == '__main__':
    main()
