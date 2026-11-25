#!/usr/bin/env python3
"""Encrypt a raw image the way the tablet's dm-crypt reads it back: AES-256-XTS,
4096-byte sectors, the sector number (64-bit little-endian) as tweak, i.e. the dm-crypt
table "aes-xts-plain64 KEY 0 DEV 0 2 sector_size:4096 iv_large_sectors".

usage: nbd-encrypt.py [-d] IN OUT HEXKEY      (-d decrypts)

The point is not secrecy. The images go to the tablet over USB as network block
devices, and its high-speed receiver cannot take some bit patterns (long runs of 0xCC):
ciphertext has none.
"""
import os
import sys
from concurrent.futures import ProcessPoolExecutor

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

SECTOR = 4096
CHUNK = 32 << 20


def work(args):
    src, dst, key, off, length, decrypt = args
    aes = algorithms.AES(key)
    fi = os.open(src, os.O_RDONLY)
    fo = os.open(dst, os.O_WRONLY)
    data = os.pread(fi, length, off)
    out = bytearray(len(data))
    view = memoryview(data)
    for i in range(0, len(data), SECTOR):
        c = Cipher(aes, modes.XTS(((off + i) // SECTOR).to_bytes(8, 'little') + bytes(8)))
        op = c.decryptor() if decrypt else c.encryptor()
        out[i:i + SECTOR] = op.update(view[i:i + SECTOR])
    os.pwrite(fo, out, off)
    os.close(fi)
    os.close(fo)
    return length


def main():
    argv = sys.argv[1:]
    decrypt = bool(argv) and argv[0] == '-d'
    if decrypt:
        argv = argv[1:]
    if len(argv) != 3:
        sys.exit(__doc__)
    src, dst, key = argv[0], argv[1], bytes.fromhex(argv[2])
    size = os.path.getsize(src)
    if len(key) != 64 or size % SECTOR:
        sys.exit('need a 64-byte key and a size that is a multiple of %d' % SECTOR)
    with open(dst, 'wb') as f:
        f.truncate(size)
    jobs = [(src, dst, key, off, min(CHUNK, size - off), decrypt) for off in range(0, size, CHUNK)]
    with ProcessPoolExecutor(max_workers=8) as pool:
        done = sum(pool.map(work, jobs))
    assert done == size


if __name__ == '__main__':
    main()
