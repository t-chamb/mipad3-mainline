#!/usr/bin/env python3
"""Convert the Mi Pad 3's storage for multi-boot, from the host, one stage per call.

The tablet runs the mainline boot image in its rescue shell (boot menu, "Rescue
shell"), with nothing of the eMMC mounted. Every step is one plain command sent over
the serial shell and checked here by its exit status and output; the first thing that
is not as expected stops the stage. Nothing is written by "status" and "check".

  status   what is there: file system size, the table against the new one, volumes
  check    read-only file system check of userdata, and the new table's checks
  shrink   make the ext4 file system of userdata --keep-mib large
  gpt      write the new partition table (images from gpt-plan.py in --gpt)
  lvm      make the volume group and Android's volumes in the new partition
  map      where each volume lies in the partition (for writing images from 19.1)

usage: multiboot-convert.py [--socket PATH] --gpt DIR --keep-mib N STAGE
  --socket PATH: a rehearsal guest's serial port (a unix socket) in the place of the
                 tablet's USB serial port (which needs root: run under sudo)
"""
import argparse, importlib.util, os, re, socket, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
SHELL = os.environ.get('SPIKE_SHELL', os.path.join(os.path.dirname(HERE), 'spike-shell.py'))
spec = importlib.util.spec_from_file_location('spike_shell', SHELL)
ss = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ss)

DISK, UD, PV, VG, H = '/dev/mmcblk0', '/dev/mmcblk0p31', '/dev/mmcblk0p27', 'cappu', '/bin/cappu-helper'
VOLUMES = (('los24_system', 6144), ('los24_vendor', 1024), ('los24_data', 16384),
           ('los24_metadata', 64), ('los24_misc', 4))


class Stop(Exception):
    pass


class Tablet:
    def __init__(self, a):
        if a.socket:
            s = socket.socket(socket.AF_UNIX)
            s.connect(a.socket)
            self.keep = s
            self.fd = s.fileno()
        else:
            self.fd = ss.open_raw(ss.find_tty(a.wait))
        ss.drain(self.fd)
        self.log = open(a.log, 'a') if a.log else None
        self.cmdfile = os.path.join(os.environ.get('TMPDIR', '/tmp'), 'cappu-cmd-%d.sh' % os.getpid())
        # The first bytes after the port opens can be lost: do not let that be a command.
        for n in range(5):
            word = 'cappu-hello-%d-%d' % (os.getpid(), n)
            try:
                if ss.run(self.fd, 'echo ' + word, 5).strip() == word:
                    break
            except TimeoutError:
                pass
            ss.drain(self.fd, 1.0)
        else:
            raise SystemExit('STOP: the shell does not answer')

    def note(self, text):
        print(text, flush=True)
        if self.log:
            self.log.write('%s %s\n' % (time.strftime('%F %T'), text))
            self.log.flush()

    def sh(self, cmd, timeout=120, show=True):
        """Run one command; returns (exit status, output)."""
        self.note('$ ' + cmd)
        # The command travels as a file whose checksum the tablet reports back (and
        # reads back), so what runs is exactly what was sent; the line that starts it
        # is the same every time.
        with open(self.cmdfile, 'w') as f:
            f.write(cmd + '\n')
        if not ss.upload(self.fd, self.cmdfile, '/tmp/cmd.sh'):
            raise Stop('the command did not arrive intact: %s' % cmd)
        out = ss.run(self.fd, '/bin/cappu-helper run /tmp/cmd.sh; echo "rc=$?"', timeout)
        m = re.search(r'rc=(\d+)\s*$', out)
        if not m:
            raise Stop('no exit status from: %s\n%s' % (cmd, out[-400:]))
        body = out[:m.start()].rstrip('\n')
        if show and body:
            self.note('\n'.join('  ' + l for l in body.splitlines()))
        self.note('  -> exit %s' % m.group(1))
        return int(m.group(1)), body

    def need(self, cmd, timeout=120, ok=(0,), expect=None):
        rc, out = self.sh(cmd, timeout)
        if rc not in ok:
            raise Stop('exit %d from: %s' % (rc, cmd))
        if expect and expect not in out:
            raise Stop('"%s" not in the output of: %s' % (expect, cmd))
        return out

    def upload(self, path, target):
        self.note('upload %s -> %s' % (path, target))
        if not ss.upload(self.fd, path, target):
            raise Stop('upload of %s did not verify' % path)


def not_mounted(t):
    rc, out = t.sh('grep mmcblk0 /proc/mounts')
    if rc != 1 or out.strip():
        raise Stop('a partition of the eMMC is mounted')
    rc, out = t.sh('grep . /sys/block/dm-*/dm/name')
    if rc == 0 and out.strip():
        raise Stop('device-mapper devices are active: %s' % out.strip())


def ext4_bytes(t):
    out = t.need('%s ext4size %s' % (H, UD))
    return int(out.split()[-1])


def send_table(t, a):
    for f in ('pgpt-first34.bin', 'sgpt-last33.bin'):
        t.upload(os.path.join(a.gpt, f), '/tmp/' + f)
    return '%s gptwrite %s /tmp/pgpt-first34.bin /tmp/sgpt-last33.bin' % (H, DISK)


def status(t, a):
    t.sh('grep mmcblk0 /proc/mounts')
    t.sh('%s ext4size %s' % (H, UD))
    t.sh(send_table(t, a))
    t.sh('%s minsize %s 10240' % (H, PV))
    t.sh('lvm lvs')


def check(t, a):
    not_mounted(t)
    size = ext4_bytes(t)
    t.note('userdata file system: %d MiB' % (size >> 20))
    t.need('e2fsck -f -n %s' % UD, timeout=3600)
    rc, out = t.sh(send_table(t, a))
    if size > a.keep_mib << 20:
        if rc == 0 or 'does not fit' not in out:
            raise Stop('the table check should have refused: the file system is not shrunk yet')
        t.note('as expected before the shrink: the new table is refused')
    elif rc != 0:
        raise Stop('the new table did not pass its checks')


def shrink(t, a):
    not_mounted(t)
    before = ext4_bytes(t)
    want = a.keep_mib << 20
    if before == want:
        t.note('already %d MiB' % a.keep_mib)
        return
    if before < want:
        raise Stop('the file system is smaller than --keep-mib already')
    t.need('e2fsck -f -p %s' % UD, timeout=3600, ok=(0, 1))
    t.need('resize2fs %s %dM' % (UD, a.keep_mib), timeout=4 * 3600)
    t.need('e2fsck -f -n %s' % UD, timeout=3600)
    after = ext4_bytes(t)
    if after != want:
        raise Stop('file system is %d bytes, expected %d' % (after, want))
    t.note('userdata file system: %d MiB -> %d MiB' % (before >> 20, after >> 20))


def gpt(t, a):
    not_mounted(t)
    if ext4_bytes(t) > a.keep_mib << 20:
        raise Stop('shrink first')
    cmd = send_table(t, a)
    t.need(cmd, expect='checks passed')
    t.need(cmd + ' write', expect='written and read back')
    rc, _ = t.sh('%s minsize %s 10240' % (H, PV))
    if rc != 0:
        t.note('the kernel still has the old table: restart into the rescue shell before "lvm"')


def lvm(t, a):
    not_mounted(t)
    t.need('%s minsize %s 10240' % (H, PV))
    rc, out = t.sh('lvm pvs %s' % PV)
    if rc == 0 and VG in out:
        raise Stop('%s is a physical volume of %s already' % (PV, VG))
    # Hand the freed blocks back to the eMMC: they still hold what LineageOS 19.1 once
    # wrote there. Not every eMMC (or emulation) takes it; the volumes do not need it.
    if a.no_discard:
        t.note('no discard of %s (--no-discard)' % PV)
    else:
        rc, _ = t.sh('blkdiscard %s' % PV, timeout=1800)
        if rc != 0:
            t.note('no discard of %s (exit %d): carrying on' % (PV, rc))
    t.need('lvm pvcreate -y %s' % PV)
    t.need('lvm vgcreate %s %s' % (VG, PV))
    for name, mib in VOLUMES:
        t.need('lvm lvcreate -y -L %dM -n %s %s' % (mib, name, VG))
    t.need('lvm lvs %s' % VG)
    t.need('lvm vgchange -an %s' % VG)


def volume_map(t, a):
    """Where each volume lies inside the partition, in MiB: for writing images from
    LineageOS 19.1, whose kernel has no need of lvm for that. One line per volume in
    --map-out: NAME OFFSET_MIB SIZE_MIB. Stops at a volume in more than one piece."""
    q = '--noheadings --nosuffix --units s --separator :'
    pe_start = int(t.need('lvm pvs %s -o pe_start %s' % (q, PV)).split()[-1])
    extent = int(t.need('lvm vgs %s -o vg_extent_size %s' % (q, VG)).split()[-1])
    out = t.need('lvm lvs %s --segments -o lv_name,seg_start_pe,seg_size_pe,seg_pe_ranges %s' % (q, VG))
    lines, seen = [], set()
    for row in out.splitlines():
        f = row.strip().split(':')
        if len(f) < 5:
            continue
        name, start_pe, size_pe, dev, rng = f[0], int(f[1]), int(f[2]), f[3], f[4]
        if name in seen or start_pe != 0:
            raise Stop('%s is in more than one piece' % name)
        seen.add(name)
        if dev != PV:
            raise Stop('%s is on %s' % (name, dev))
        first = int(rng.split('-')[0])
        off, size = pe_start + first * extent, size_pe * extent
        if off % 2048 or size % 2048:
            raise Stop('%s is not on MiB boundaries' % name)
        lines.append('%s %d %d' % (name, off // 2048, size // 2048))
    if not lines:
        raise Stop('no volumes')
    t.note('volume, offset in %s (MiB), size (MiB):' % PV)
    for l in lines:
        t.note('  ' + l)
    if a.map_out:
        with open(a.map_out, 'w') as f:
            f.write('\n'.join(lines) + '\n')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--socket')
    ap.add_argument('--wait', type=int, default=60)
    ap.add_argument('--gpt', required=True)
    ap.add_argument('--keep-mib', type=int, required=True)
    ap.add_argument('--log')
    ap.add_argument('--no-discard', action='store_true',
                    help='lvm stage: skip blkdiscard (an emulated eMMC writes zeros for it)')
    ap.add_argument('--map-out', help='file for the "map" stage to write')
    ap.add_argument('stage', choices=('status', 'check', 'shrink', 'gpt', 'lvm', 'map'))
    a = ap.parse_args()
    t = Tablet(a)
    t.note('== %s (keep %d MiB)' % (a.stage, a.keep_mib))
    try:
        {'map': volume_map}.get(a.stage, globals().get(a.stage))(t, a)
    except (Stop, TimeoutError, RuntimeError) as e:
        t.note('STOP: %s' % e)
        sys.exit(1)
    t.note('== %s done' % a.stage)


if __name__ == '__main__':
    main()
