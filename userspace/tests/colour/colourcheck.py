#!/usr/bin/env python3
"""Colour check of a screencap of a patch clip against the YUV the clip really carries.

The clip's first frame is decoded on the host (ffmpeg, yuv420p) and the 8x4 patch centres
taken from it; the screencap's video rectangle is the bounding box of non-black pixels and
its patch centres are averaged over 7x7 pixels. Every model is a YCbCr->RGB conversion
(BT.601 / BT.709, narrow / full) followed by what SurfaceFlinger may do to the layer:
  none     nothing (output transfer and primaries equal the layer's: what
           debug.sf.treat_170m_as_sRGB=1 gives a BT.709 layer)
  170m     SMPTE 170M decoded, sRGB encoded (Android's default for SDR video)
  g625     primaries BT.601-625 -> BT.709 (sRGB transfer on both sides)
  g525     primaries BT.601-525 (SMPTE C) -> BT.709
  g2020    primaries BT.2020 -> BT.709 (with the BT.2020 matrix)
usage: colourcheck.py SHOT.png CLIP EXPECT [TOL_MEAN TOL_MAX]   (default tolerance: mean 1.0, max 3.0)
  EXPECT: matrix/range/post, e.g. 709n/none, 601n/g625, 709f/170m
Prints one line: PASS/FAIL, the error against EXPECT, and the best-fitting model.
"""
import os
import subprocess
import sys

import numpy as np
from PIL import Image

COLS, ROWS = 8, 4


def to_rgb(Y, U, V, mtx, full):
    if mtx == '601':
        kr, kb = 0.299, 0.114
    elif mtx == '2020':
        kr, kb = 0.2627, 0.0593
    else:
        kr, kb = 0.2126, 0.0722
    kg = 1 - kr - kb
    if full:
        y = Y / 255.0
        u = (U - 128) / 255.0
        v = (V - 128) / 255.0
    else:
        y = (Y - 16) / 219.0
        u = (U - 128) / 224.0
        v = (V - 128) / 224.0
    r = y + 2 * (1 - kr) * v
    b = y + 2 * (1 - kb) * u
    g = (y - kr * r - kb * b) / kg
    return np.clip(np.stack([r, g, b], -1), 0, 1)


def srgb_eotf(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb_oetf(l):
    l = np.clip(l, 0, 1)
    return np.where(l <= 0.0031308, l * 12.92, 1.055 * l ** (1 / 2.4) - 0.055)


def bt709_eotf(c):  # inverse of the BT.709 / SMPTE 170M OETF
    return np.where(c < 0.081, c / 4.5, ((c + 0.099) / 1.099) ** (1 / 0.45))


def rgb2xyz(prim, white=(0.3127, 0.3290)):
    xy = np.array(prim)
    XYZ = np.array([[x / y, 1.0, (1 - x - y) / y] for x, y in xy]).T
    wx, wy = white
    W = np.array([wx / wy, 1.0, (1 - wx - wy) / wy])
    S = np.linalg.solve(XYZ, W)
    return XYZ * S


P709 = [(0.64, 0.33), (0.30, 0.60), (0.15, 0.06)]
P625 = [(0.64, 0.33), (0.29, 0.60), (0.15, 0.06)]
P525 = [(0.630, 0.340), (0.310, 0.595), (0.155, 0.070)]
P2020 = [(0.708, 0.292), (0.170, 0.797), (0.131, 0.046)]


def post(rgb, how):
    if how == 'none':
        return rgb
    if how == '170m':
        return srgb_oetf(bt709_eotf(rgb))
    src = {'g625': P625, 'g525': P525, 'g2020': P2020}[how]
    M = np.linalg.inv(rgb2xyz(P709)) @ rgb2xyz(src)
    lin = srgb_eotf(rgb) @ M.T
    return srgb_oetf(lin)


def ref_patches(clip):
    info = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                           'stream=width,height', '-of', 'csv=p=0', clip],
                          capture_output=True, text=True, check=True).stdout.strip().split(',')
    W, H = int(info[0]), int(info[1])
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', clip, '-frames:v', '1', '-f', 'rawvideo',
                          '-pix_fmt', 'yuv420p', '-'], capture_output=True, check=True).stdout
    cw, ch = (W + 1) // 2, (H + 1) // 2
    d = np.frombuffer(raw, np.uint8)
    Y = d[:W * H].reshape(H, W).astype(float)
    U = d[W * H:W * H + cw * ch].reshape(ch, cw).astype(float)
    V = d[W * H + cw * ch:W * H + 2 * cw * ch].reshape(ch, cw).astype(float)
    out = []
    for i in range(COLS * ROWS):
        yy = (2 * (i // COLS) + 1) * H // (2 * ROWS)
        xx = (2 * (i % COLS) + 1) * W // (2 * COLS)
        out.append((Y[yy, xx], U[yy // 2, xx // 2], V[yy // 2, xx // 2]))
    return np.array(out), W, H


def shot_patches(png):
    a = np.array(Image.open(png).convert('RGB')).astype(float)
    ys, xs = np.where(a.max(-1) > 8)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    got = []
    for i in range(COLS * ROWS):
        y = y0 + int((i // COLS + 0.5) * (y1 - y0) / ROWS)
        x = x0 + int((i % COLS + 0.5) * (x1 - x0) / COLS)
        got.append(a[y - 3:y + 4, x - 3:x + 4].reshape(-1, 3).mean(0))
    return np.array(got), (x0, y0, x1 - x0, y1 - y0)


def main():
    png, clip, expect = sys.argv[1:4]
    # tolerances below the gap to the next best model
    tmean = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0
    tmax = float(sys.argv[5]) if len(sys.argv) > 5 else 3.0
    P, W, H = ref_patches(clip)
    got, rect = shot_patches(png)
    models = {}
    for m in ('601', '709', '2020'):
        for full in (False, True):
            rgb = to_rgb(P[:, 0], P[:, 1], P[:, 2], m, full)
            for how in ('none', '170m', 'g625', 'g525', 'g2020'):
                models['%s%s/%s' % (m, 'f' if full else 'n', how)] = post(rgb, how) * 255
    err = {k: (np.abs(got - v).mean(), np.abs(got - v).max()) for k, v in models.items()}
    best = sorted(err, key=lambda k: err[k][0])
    em, ex = err[expect]
    ok = em <= tmean and ex <= tmax
    print('%s %-34s %4dx%-4d rect %dx%d  %-10s mean %4.1f max %4.0f | best %-10s %4.1f, next %-10s %4.1f' % (
        'PASS' if ok else 'FAIL', os.path.basename(png), W, H, rect[2], rect[3], expect, em, ex,
        best[0], err[best[0]][0], best[1], err[best[1]][0]))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
