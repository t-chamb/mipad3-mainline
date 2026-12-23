#!/usr/bin/env python3
"""gst-decode-cmp.py DIR: PSNR of the decoded NV12 files of gst-decode-check.sh.

Per size: h264 hardware decode against the source frames, vp8/vp9 hardware decode
against libvpx's decode of the same stream (and against the source). Prints the
frame count of each file, the minimum and mean PSNR of the luma and chroma planes,
and the number of frames that are bit-identical.
"""
import math
import os
import sys

import numpy as np


def frames(path, w, h):
    size = w * h * 3 // 2
    data = np.fromfile(path, dtype=np.uint8)
    n = len(data) // size
    if len(data) != n * size:
        print(f"  {os.path.basename(path)}: {len(data)} bytes, not a whole number of frames")
    return data[: n * size].reshape(n, size)


def psnr(a, b):
    mse = np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)
    return math.inf if mse == 0 else 10 * math.log10(255 * 255 / mse)


def compare(d, a, b, w, h):
    pa, pb = os.path.join(d, a), os.path.join(d, b)
    if not (os.path.exists(pa) and os.path.exists(pb)):
        print(f"{b} vs {a}: missing file")
        return
    fa, fb = frames(pa, w, h), frames(pb, w, h)
    n = min(len(fa), len(fb))
    ys, cs, same = [], [], 0
    for i in range(n):
        ys.append(psnr(fa[i][: w * h], fb[i][: w * h]))
        cs.append(psnr(fa[i][w * h:], fb[i][w * h:]))
        same += bool(np.array_equal(fa[i], fb[i]))
    fin = lambda v: [x for x in v if x != math.inf] or [math.inf]
    print(f"{b} vs {a}: frames {len(fb)}/{len(fa)}, identical {same}, "
          f"Y min {min(ys):.1f} mean {np.mean(fin(ys)):.1f} dB, "
          f"C min {min(cs):.1f} mean {np.mean(fin(cs)):.1f} dB")


def main():
    d = sys.argv[1]
    for w, h in ((1280, 720), (1920, 1080)):
        print(f"== {w}x{h}")
        for c in ("h264", "vp8", "vp9"):
            compare(d, f"{c}-sw-{w}.nv12", f"{c}-hw-{w}.nv12", w, h)
            compare(d, f"src-{w}.nv12", f"{c}-hw-{w}.nv12", w, h)


if __name__ == "__main__":
    main()
