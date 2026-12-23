#!/bin/sh
# gst-decode-check.sh: the hardware decoders through GStreamer (gst-plugins-good +cappu5,
# MT21C decoder output through the MDP), on the tablet's Ubuntu, as root.
# Writes raw NV12 files to /var/tmp/gstdec for the host to compare (gst-decode-cmp.py):
#   h264-W: test pattern (src) -> v4l2h264enc (openh264enc at 1080p) -> v4l2h264dec (hw) and openh264dec
#   vp8-W:  test pattern -> v4l2vp8enc (vp8enc at 1080p) -> v4l2vp8dec (hw) and vp8dec (libvpx)
#   vp9-W:  test pattern -> vp9enc (libvpx) -> v4l2vp9dec (hw) and vp9dec (libvpx)
# Sizes 1280x720 and 1920x1080 (neither height a multiple of the 32-row MT21C tile).
set -eu
D=/var/tmp/gstdec
mkdir -p $D && cd $D && rm -f ./*.nv12 ./*.h264 ./*.webm ./*.txt
N=30
gl() { gst-launch-1.0 -q "$@"; }
for wh in 1280x720 1920x1080; do
  w=${wh%x*} h=${wh#*x}
  RAW="video/x-raw,format=NV12,width=$w,height=$h,framerate=30/1"
  OUT="video/x-raw,format=NV12,width=$w,height=$h"   # decoded streams carry no framerate
  gl videotestsrc num-buffers=$N pattern=smpte ! $RAW ! filesink location=src-$w.nv12
  SRC="filesrc location=src-$w.nv12 ! rawvideoparse format=nv12 width=$w height=$h framerate=30/1"
  # the hardware encoders take sizes on a 16-pixel grid from 160x128 only (1080 is not on it),
  # so a size they refuse is encoded in software; enc.txt says which encoder made each stream
  if gl $SRC ! v4l2h264enc ! video/x-h264,profile=main ! h264parse ! video/x-h264,stream-format=byte-stream \
       ! filesink location=t-$w.h264 2>/dev/null; then echo "h264-$w v4l2h264enc" >> enc.txt
  else gl $SRC ! videoconvert ! video/x-raw,format=I420 ! openh264enc ! h264parse ! video/x-h264,stream-format=byte-stream ! filesink location=t-$w.h264
       echo "h264-$w openh264enc" >> enc.txt; fi
  gl filesrc location=t-$w.h264 ! h264parse ! v4l2h264dec ! $OUT ! filesink location=h264-hw-$w.nv12
  gl filesrc location=t-$w.h264 ! h264parse ! openh264dec ! videoconvert ! $OUT ! filesink location=h264-sw-$w.nv12
  if gl $SRC ! v4l2vp8enc ! webmmux ! filesink location=t-$w-vp8.webm 2>/dev/null; then echo "vp8-$w v4l2vp8enc" >> enc.txt
  else gl $SRC ! videoconvert ! video/x-raw,format=I420 ! vp8enc deadline=1 cpu-used=8 target-bitrate=4000000 \
       ! webmmux ! filesink location=t-$w-vp8.webm
       echo "vp8-$w vp8enc" >> enc.txt; fi
  V8="filesrc location=t-$w-vp8.webm ! matroskademux"
  gl $V8 ! v4l2vp8dec ! $OUT ! filesink location=vp8-hw-$w.nv12
  gl $V8 ! vp8dec ! videoconvert ! $OUT ! filesink location=vp8-sw-$w.nv12
  gl filesrc location=src-$w.nv12 ! rawvideoparse format=nv12 width=$w height=$h framerate=30/1 \
     ! videoconvert ! video/x-raw,format=I420 ! vp9enc deadline=1 cpu-used=8 target-bitrate=4000000 ! webmmux ! filesink location=t-$w-vp9.webm
  gl filesrc location=t-$w-vp9.webm ! matroskademux ! v4l2vp9dec ! $OUT ! filesink location=vp9-hw-$w.nv12
  gl filesrc location=t-$w-vp9.webm ! matroskademux ! vp9dec ! videoconvert ! $OUT ! filesink location=vp9-sw-$w.nv12
done
# which elements playbin would take, and whether the MDP imports the decoder's buffers
gst-inspect-1.0 v4l2h264dec | grep -E "Long-name|Rank" > elements.txt
gst-inspect-1.0 v4l2vp8dec | grep -E "Rank" >> elements.txt
gst-inspect-1.0 v4l2vp9dec | grep -E "Rank" >> elements.txt
GST_DEBUG=v4l2bufferpool:5 gst-launch-1.0 -q filesrc location=t-1920.h264 ! h264parse ! v4l2h264dec ! fakesink 2>&1 \
  | grep -c "v4l2convert0:pool0:sink> copy" | sed "s/^/frames copied into the MDP (0 = dma-buf import): /" > iomode.txt || true
ls -l $D | awk '{print $5, $9}'
cat enc.txt elements.txt iomode.txt
echo GST-DECODE-DONE
