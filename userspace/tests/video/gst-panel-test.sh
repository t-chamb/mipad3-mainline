#!/bin/sh
# GStreamer on the tablet's Ubuntu at the panel's size: the V4L2 encoders (mtk-vcodec-enc)
# fed raw NV12 files, and the MDP (v4l2convert) scaling panel-size frames down to a size
# the H.264 encoder takes. Writes the bitstreams and a log; the host compares them against
# the inputs (PSNR).
#
# usage: gst-panel-test.sh DIR
#   DIR holds the inputs (NV12, 60 frames at 30 fps):
#     land-1280x720.nv12 land-1408x1056.nv12 port-816x1088.nv12
#     land-2048x1536.nv12 port-1536x2048.nv12
#   and gets the outputs, out-*.h264 / out-*.webm, and gst-panel-test.log.
set -u
D=${1:?usage: gst-panel-test.sh DIR}
cd "$D" || exit 1
LOG=gst-panel-test.log
: > $LOG
say() { echo "$*" | tee -a $LOG; }

say "== $(date -Is) $(uname -r)"
say "$(dpkg-query -W -f '${Package} ${Version}\n' gstreamer1.0-plugins-good libgstreamer1.0-0 2>&1)"
v4l2-ctl --list-devices >> $LOG 2>&1
for v in /dev/video*; do
  n=$(cat /sys/class/video4linux/$(basename $v)/name 2>/dev/null)
  say "-- $v $n"
  v4l2-ctl -d $v --list-formats-out-ext 2>/dev/null | grep -E "'|Size" | head -6 >> $LOG
  v4l2-ctl -d $v --list-formats-ext 2>/dev/null | grep -E "'|Size" | head -6 >> $LOG
done
gst-inspect-1.0 2>/dev/null | grep -E '^video4linux2' >> $LOG

raw() { # file width height
  echo "filesrc location=$1 ! rawvideoparse format=nv12 width=$2 height=$3 framerate=30/1"
}
run() { # name pipeline...
  name=$1; shift
  n=$(dmesg 2>/dev/null | wc -l)
  t0=$(date +%s.%N)
  timeout 120 gst-launch-1.0 -q "$@" >> $LOG 2>&1
  rc=$?
  t1=$(date +%s.%N)
  say "RESULT $name rc=$rc seconds=$(awk "BEGIN { printf \"%.2f\", $t1 - $t0 }")"
  dmesg 2>/dev/null | tail -n +$((n + 1)) | grep -iE 'vcodec|vpu|mdp|iommu|m4u|segfault|Oops|BUG' \
    | tail -5 | sed "s/^/  dmesg: /" | tee -a $LOG
}

# without a level in the caps GStreamer picks the lowest the driver offers (1.0)
H264='v4l2h264enc ! video/x-h264,stream-format=byte-stream,alignment=au,profile=high,level=(string)4.2 ! h264parse'
run enc-h264-1280x720  $(raw land-1280x720.nv12 1280 720)   ! $H264 ! filesink location=out-h264-1280x720.h264
run enc-h264-1408x1056 $(raw land-1408x1056.nv12 1408 1056) ! $H264 ! filesink location=out-h264-1408x1056.h264
run enc-h264-816x1088  $(raw port-816x1088.nv12 816 1088)   ! $H264 ! filesink location=out-h264-816x1088.h264
run enc-vp8-1280x720   $(raw land-1280x720.nv12 1280 720)   ! v4l2vp8enc ! webmmux ! filesink location=out-vp8-1280x720.webm
run enc-vp8-1408x1056  $(raw land-1408x1056.nv12 1408 1056) ! v4l2vp8enc ! webmmux ! filesink location=out-vp8-1408x1056.webm
# the panel's frames through the MDP, then the encoder
run mdp-h264-2048x1536-to-1408x1056 $(raw land-2048x1536.nv12 2048 1536) ! v4l2convert \
  ! video/x-raw,format=NV12,width=1408,height=1056 ! $H264 ! filesink location=out-mdp-h264-1408x1056.h264
run mdp-h264-1536x2048-to-816x1088 $(raw port-1536x2048.nv12 1536 2048) ! v4l2convert \
  ! video/x-raw,format=NV12,width=816,height=1088 ! $H264 ! filesink location=out-mdp-h264-816x1088.h264
# the MDP alone: the panel's frames scaled down to 720p
run mdp-2048x1536-to-1280x720 $(raw land-2048x1536.nv12 2048 1536) ! v4l2convert \
  ! video/x-raw,format=NV12,width=1280,height=720 ! filesink location=out-mdp-1280x720.nv12
say "== done $(date -Is)"
