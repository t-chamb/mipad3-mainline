#!/usr/bin/env python3
"""The colour conversion a video layer should get, from its dataspace and from the clip's own
tags (Android's defaults for what is untagged), for colourcheck.py.

usage: expect.py DATASPACE CLIP TREAT
  DATASPACE  the layer's dataspace as SurfaceFlinger reports it (0x...)
  TREAT      1 if debug.sf.treat_170m_as_sRGB is set (no SMPTE 170M -> sRGB conversion)
prints: EXPECT_FROM_DATASPACE EXPECT_FROM_TAGS DATASPACE_FROM_TAGS
EXPECT is matrix+range/post as colourcheck.py takes it (601n/none, 709f/170m, 2020n/g2020, ...).
"""
import json, subprocess, sys

def model(std, tr, rng, treat):
    m = {1: '709', 2: '601', 3: '601', 4: '601', 5: '601', 6: '2020', 7: '2020'}.get(std, '601')
    r = 'f' if rng == 1 else 'n'
    # SurfaceFlinger (RenderEngine) converts the SMPTE 170M transfer unless
    # treat_170m_as_sRGB, which takes BT.601 (625 and 525) and BT.709 layers with that
    # transfer for sRGB as they are (measured: no gamut step for 0x10c20000 nor 0x10c40000);
    # BT.2020 primaries are converted to BT.709 either way (measured on 0x10c60000)
    if std in (6, 7):
        post = 'g2020'
    elif tr == 3 and not treat:
        post = '170m'
    else:
        post = 'none'
    return '%s%s/%s' % (m, r, post)

def from_tags(clip):
    s = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                                   'stream=width,height,color_space,color_range,color_primaries,color_transfer',
                                   '-of', 'json', clip], capture_output=True, text=True, check=True).stdout)['streams'][0]
    W, H = s['width'], s['height']
    # ColorUtils::setDefaultCodecColorAspectsIfNeeded()
    if W >= 3840 or H >= 3840 or W * H >= 3840 * 1634:
        dprim, dmat = 'bt2020', 'bt2020nc'
    elif (W <= 720 and 480 < H <= 576) or (H <= 720 and 480 < W <= 576):
        dprim, dmat = 'bt470bg', 'bt470bg'
    elif (W <= 720 and H <= 480) or (H <= 720 and W <= 480):
        dprim, dmat = 'smpte170m', 'smpte170m'
    else:
        dprim, dmat = 'bt709', 'bt709'
    prim = s.get('color_primaries', 'unknown'); prim = dprim if prim in ('unknown', 'unspecified') else prim
    mat = s.get('color_space', 'unknown'); mat = dmat if mat in ('unknown', 'unspecified') else mat
    rng = 1 if s.get('color_range') == 'pc' else 2
    # the dataspace's standard is chosen from primaries and matrix together (ColorUtils::
    # getDataSpaceForColorAspects): BT.709 primaries with a BT.601 matrix -> BT601_625 or 525 by
    # the primaries... keep it simple: the matrix decides the conversion, the primaries the gamut
    if mat == 'bt709':
        std = 1
    elif mat in ('bt2020nc', 'bt2020c'):
        std = 6
    else:  # bt470bg / smpte170m matrix
        std = 4 if prim == 'smpte170m' else 2
    return std, 3, rng

def main():
    ds = int(sys.argv[1], 16) if sys.argv[1].startswith('0x') else 0
    treat = sys.argv[3] == '1'
    std, tr, rng = (ds >> 16) & 63, (ds >> 22) & 31, (ds >> 27) & 7
    tstd, ttr, trng = from_tags(sys.argv[2])
    tds = (tstd << 16) | (ttr << 22) | (trng << 27)
    print(model(std, tr, rng, treat), model(tstd, ttr, trng, treat), '0x%x' % tds)

if __name__ == '__main__':
    main()
