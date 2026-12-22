#!/usr/bin/env python3
"""Rehearsal in the arm64 guest: the tablet's own initramfs binaries (cappu-helper,
toybox, static lvm and e2fsprogs), driven over the rescue shell like the tablet.
phase "fill": put files on the data file system and remember their checksums;
phase "verify": compare them after the conversion, mark and check the volumes, and
make a small Linux root. The conversion itself is multiboot-convert.py."""
import importlib.util, json, os, socket, sys
M = '/mnt/aosp/tmp/work/multiboot'
spec = importlib.util.spec_from_file_location('ss', '/mnt/aosp/tmp/work/spike-shell.py')
ss = importlib.util.module_from_spec(spec); spec.loader.exec_module(ss)
R = M + '/vm/arm64'
s = socket.socket(socket.AF_UNIX); s.connect(R + '/shell.sock'); fd = s.fileno(); ss.drain(fd)
NDIRS = 60
for n in range(5):      # the first bytes after the port opens can be lost
    try:
        if ss.run(fd, 'echo hello-%d' % n, 5).strip() == 'hello-%d' % n:
            break
    except TimeoutError:
        pass
    ss.drain(fd, 1.0)


def sh(cmd, timeout=300):
    out = ss.run(fd, cmd + '; echo "rc=$?"', timeout)
    body, _, rc = out.rpartition('rc=')
    return int(rc.strip() or 99), body.strip()


def need(cmd, timeout=300):
    rc, out = sh(cmd, timeout)
    if rc != 0:
        sys.exit('FAIL (exit %d): %s\n%s' % (rc, cmd, out[-600:]))
    return out


def sums():
    d = {}
    for i in range(NDIRS):
        for f in 'ab':
            d['d%d/%s' % (i, f)] = need('sha256sum /mnt/d%d/%s' % (i, f)).split()[0]
    return d


phase = sys.argv[1]
if phase == 'fill':
    need('mount -t ext4 /dev/mmcblk0p31 /mnt')
    for i in range(NDIRS):
        need('mkdir /mnt/d%d' % i)
        need('dd if=/dev/urandom of=/mnt/d%d/a bs=1M count=4 2>/dev/null' % i)
        need('dd if=/dev/urandom of=/mnt/d%d/b bs=4k count=200 2>/dev/null' % i)
    need('sync')
    json.dump(sums(), open(R + '/sums.json', 'w'))
    need('umount /mnt')
    print('FILL OK: %d files' % (2 * NDIRS))
elif phase == 'verify':
    want = json.load(open(R + '/sums.json'))
    need('mount -t ext4 -o ro /dev/mmcblk0p31 /mnt')
    got = sums()
    need('umount /mnt')
    bad = [k for k in want if got.get(k) != want[k]]
    print('DATA: %d files, %d differ' % (len(want), len(bad)))
    rc, out = sh('e2fsck -f -n /dev/mmcblk0p31', 1800)
    print('e2fsck exit %d: %s' % (rc, out.splitlines()[-1] if out else ''))
    ok = not bad and rc == 0
    vols = [l.split() for l in open(R + '/volumes.map')]
    for name, off, size in vols:
        need('echo "raw write for %s" > /tmp/m' % name)
        need('dd if=/tmp/m of=/dev/mmcblk0p27 bs=1M seek=%s conv=notrunc 2>/dev/null' % off)
    need('sync'); need('echo 3 > /proc/sys/vm/drop_caches')
    need('lvm vgchange -ay --sysinit cappu', 120)
    for name, off, size in vols:
        head = need('dd if=/dev/mapper/cappu-%s bs=4k count=1 2>/dev/null | head -n 1' % name)
        good = head == 'raw write for %s' % name
        ok &= good
        print('%-16s %r %s' % (name, head, 'OK' if good else 'WRONG'))
    need('lvm lvcreate -y -L 64M -n linux_root cappu', 120)
    need('mke2fs -q -F -t ext4 /dev/mapper/cappu-linux_root', 300)
    need('mkdir -p /mnt2'); need('mount -t ext4 /dev/mapper/cappu-linux_root /mnt2')
    for d in ('sbin', 'dev', 'proc', 'sys'):
        need('mkdir /mnt2/%s' % d)
    need('cp /fake-init /mnt2/sbin/init'); need('umount /mnt2'); need('sync')
    need('lvm vgchange -an cappu', 120)
    print('VERIFY OK' if ok else 'VERIFY FAILED')
elif phase == 'off':
    os.write(fd, b'/bin/cappu-helper restart\n')
