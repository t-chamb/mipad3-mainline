#!/usr/bin/env python3
"""Make a LineageOS 19.1 (3.18) boot image read the mainline spike's ramoops log.

Input: the boot partition image pulled from the device. Output: the same image with
  - one reserved-memory node, ramoops-spike@90000000 (0xc0000 bytes, no-map), added to
    the DTB appended to the kernel, and
  - ramoops.mem_address/mem_size on the command line; with 3.18's default zone sizes
    its console zone starts at 0x9007f000 with 0x10000 bytes, exactly where the mainline
    spike writes its console zone (mainline: mem 0x8f000, console 0x10000, record 0x1000).
Kernel binary, ramdisk and every other header field are unchanged.

usage: los-boot-ramoops.py IN.img OUT.img
"""
import os
import struct
import subprocess
import sys
import tempfile

RESERVED = """
	reserved-memory {
		ramoops-spike@90000000 {
			reg = <0x00 0x90000000 0x00 0xc0000>;
			no-map;
		};
	};
"""
# The stock LK keeps only the first 99 characters of the boot image command line, so
# use 3.18's built-in zone sizes (console 0x10000, record 0x1000, ftrace 0x1000,
# pmsg 0x20000): its console zone then sits at 0x9007f000, 0x10000 bytes, where the
# mainline spike's ramoops node puts its own.
NEWCMD = "bootopt=64S3,32N2,64N2 ramoops.mem_address=0x90000000 ramoops.mem_size=0xc0000"


def pages(n, ps):
    return (n + ps - 1) // ps * ps


def main(src, dst):
    b = open(src, 'rb').read()
    assert b[:8] == b'ANDROID!', 'not an Android boot image'
    ks, ka, rs, ra, ss, sa, ta, ps, hv = struct.unpack('<9I', b[8:44])
    assert hv == 0 and ss == 0, 'expected header v0 without a second stage'
    name = b[48:64].rstrip(b'\0').decode()
    cmdline = b[64:576].rstrip(b'\0').decode()
    kernel = b[ps:ps + ks]
    off = ps + pages(ks, ps)
    ramdisk = b[off:off + rs]

    i = kernel.rfind(b'\xd0\x0d\xfe\xed')
    tot = struct.unpack('>I', kernel[i + 4:i + 8])[0]
    assert i + tot == len(kernel), 'DTB is not the tail of the kernel'
    dtb = kernel[i:]

    with tempfile.TemporaryDirectory() as t:
        open(f'{t}/in.dtb', 'wb').write(dtb)
        dts = subprocess.run(['dtc', '-q', '-I', 'dtb', '-O', 'dts', f'{t}/in.dtb'],
                             check=True, capture_output=True, text=True).stdout
        assert 'ramoops-spike' not in dts, 'already patched'
        # merge a second root block: dtc combines it with the existing /reserved-memory
        dts += '\n/ {' + RESERVED + '};\n'
        open(f'{t}/out.dts', 'w').write(dts)
        subprocess.run(['dtc', '-q', '-I', 'dts', '-O', 'dtb', '-o', f'{t}/out.dtb',
                        f'{t}/out.dts'], check=True)
        newdtb = open(f'{t}/out.dtb', 'rb').read()
        check = subprocess.run(['dtc', '-q', '-I', 'dtb', '-O', 'dts', f'{t}/out.dtb'],
                               check=True, capture_output=True, text=True).stdout
        assert 'ramoops-spike@90000000' in check and 'reserved-memory {' in check
        assert newdtb.count(b'\xd0\x0d\xfe\xed') == 1

        open(f'{t}/kernel', 'wb').write(kernel[:i] + newdtb)
        open(f'{t}/ramdisk', 'wb').write(ramdisk)
        # LK already prepends "root=/dev/ram androidboot.hardware=mt8173", and nothing
        # reads buildvariant, so the stock line shrinks to bootopt plus the ramoops pair
        assert cmdline.startswith('bootopt=64S3,32N2,64N2'), cmdline
        newcmd = NEWCMD
        assert len(newcmd) <= 99, 'LK keeps only 99 characters'
        base = ka - 0x80000
        subprocess.run([sys.executable, '/mnt/aosp/lineage-19.1/system/tools/mkbootimg/mkbootimg.py',
                        '--header_version', '0', '--pagesize', str(ps), '--board', name,
                        '--base', hex(base),
                        '--kernel_offset', hex(ka - base), '--ramdisk_offset', hex(ra - base),
                        '--tags_offset', hex(ta - base),
                        '--kernel', f'{t}/kernel', '--ramdisk', f'{t}/ramdisk',
                        '--cmdline', newcmd, '-o', dst], check=True)
    print('cmdline:', newcmd)
    print('wrote', dst, os.path.getsize(dst), 'bytes')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
