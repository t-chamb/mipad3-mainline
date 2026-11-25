#!/usr/bin/env python3
"""Pack programs from the unpacked Alpine packages in ./root, with the shared libraries
they need (ELF NEEDED closure), into a tar.gz that the spike unpacks over its root.
For userspace that is too big for the boot image (Mesa's GL stack needs LLVM).

usage: mk-payload.py [--skip LIST] OUT.tar[.gz] PATH [PATH...]
  PATHs are files or directories relative to ./root. LIST is the output of
  mk-vk-list.py: what the boot image already holds is left out, so that unpacking
  never replaces a file that is in use. A plain .tar is the safe choice for the spike:
  toybox sh can deadlock a pipeline, and "tar xf FILE -C /" needs none.
"""
import os
import re
import subprocess
import sys
import tarfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'root')


def needed(path):
    out = subprocess.run(['aarch64-linux-gnu-readelf', '-d', path],
                         capture_output=True, text=True).stdout
    return re.findall(r'\(NEEDED\)\s+Shared library: \[(.+?)\]', out)


def find(lib):
    for d in ('usr/lib', 'lib'):
        if os.path.lexists(os.path.join(ROOT, d, lib)):
            return os.path.join(d, lib)
    sys.exit(f'missing library {lib}')


args = sys.argv[1:]
skip = set()
if args and args[0] == '--skip':
    for line in open(args[1]):
        f = line.split()
        if len(f) > 1 and f[0] in ('file', 'slink'):
            skip.add(f[1].lstrip('/'))
    args = args[2:]
out, start = args[0], args[1:]
paths, todo = set(), []
for rel in start:           # a directory stands for every file under it
    full = os.path.join(ROOT, rel)
    if os.path.isdir(full) and not os.path.islink(full):
        for d, _, files in os.walk(full):
            todo += [os.path.relpath(os.path.join(d, f), ROOT) for f in files]
    else:
        todo.append(rel)
while todo:
    rel = todo.pop()
    if rel in paths:
        continue
    full = os.path.join(ROOT, rel)
    if not os.path.lexists(full):
        sys.exit(f'missing {rel}')
    paths.add(rel)
    if os.path.islink(full):
        todo.append(os.path.normpath(os.path.join(os.path.dirname(rel), os.readlink(full))))
    elif os.path.isfile(full) and open(full, 'rb').read(4) == b'\x7fELF':
        todo += [find(n) for n in needed(full)]

size = 0
with tarfile.open(out, 'w:gz' if out.endswith('.gz') else 'w', **({'compresslevel': 6} if out.endswith('.gz') else {})) as tar:
    for rel in sorted(paths - skip):
        full = os.path.join(ROOT, rel)
        info = tar.gettarinfo(full, arcname=rel)
        info.uid = info.gid = 0
        info.uname = info.gname = 'root'
        if info.isreg():
            size += info.size
            with open(full, 'rb') as f:
                tar.addfile(info, f)
        else:
            tar.addfile(info)
print(f'{out}: {len(paths - skip)} files ({len(paths & skip)} already in the boot image), {size / 1e6:.0f} MB unpacked, '
      f'{os.path.getsize(out) / 1e6:.0f} MB packed')
