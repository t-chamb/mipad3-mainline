#!/bin/sh
# Host side of gst-panel-test.sh: the PSNR of each bitstream (and of the MDP's own NV12
# output) against the frames that went in. For the MDP runs the reference is the panel
# frames scaled by FFmpeg (lanczos), so the figure covers the MDP's scaler and the encoder.
#
# Frames are matched by their index (setpts=N/30/TB on both), not by their time stamps.
#
# usage: gst-panel-compare.sh DIR   (DIR as given to gst-panel-test.sh, copied back)
set -u
D=${1:?usage: gst-panel-compare.sh DIR}
cd "$D" || exit 1
psnr() { # output reference width height [raw]
  out=$1 ref=$2 w=$3 h=$4
  in="-i $out"
  [ "${5:-}" = raw ] && in="-f rawvideo -pix_fmt nv12 -s ${w}x$h -i $out"
  [ -s "$out" ] || { echo "$out: missing or empty"; return; }
  # shellcheck disable=SC2086
  n=$(ffmpeg -nostats $in -map 0:v -f null - 2>&1 | sed -n 's/.*frame= *\([0-9]*\).*/\1/p' | tail -1)
  # shellcheck disable=SC2086
  p=$(ffmpeg -nostats $in -f rawvideo -pix_fmt nv12 -s ${w}x$h -i "$ref" \
    -lavfi "[0:v]setpts=N/30/TB[a];[1:v]setpts=N/30/TB[b];[a][b]psnr" -f null - 2>&1 | sed -n 's/.*PSNR \(y:.*\)/\1/p')
  echo "$out: $n frames, $p"
}
psnr out-h264-1280x720.h264       land-1280x720.nv12   1280 720
psnr out-h264-1408x1056.h264      land-1408x1056.nv12  1408 1056
psnr out-h264-816x1088.h264       port-816x1088.nv12   816 1088
psnr out-vp8-1280x720.webm        land-1280x720.nv12   1280 720
psnr out-vp8-1408x1056.webm       land-1408x1056.nv12  1408 1056
psnr out-mdp-h264-1408x1056.h264  land-1408x1056.nv12  1408 1056
psnr out-mdp-h264-816x1088.h264   port-816x1088.nv12   816 1088
psnr out-mdp-1280x720.nv12        land-1280x720.nv12   1280 720 raw
