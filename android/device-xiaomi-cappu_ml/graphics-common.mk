#
# Display side of the graphics stack, the same for software rendering and the GPU:
# buffers from minigbm (dumb buffers of mediatek-drm: the mediatek backend of minigbm
# wants ioctls that only ChromeOS kernels have, the generic one does not), composition
# by drm_hwcomposer on the KMS device.
#

$(call soong_config_set,minigbm,platform,generic)

PRODUCT_PACKAGES += \
    com.android.hardware.graphics.composer.drm_hwcomposer \
    android.hardware.graphics.allocator-service.minigbm \
    android.hardware.graphics.mapper@4.0-impl.minigbm \
    mapper.minigbm

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.gralloc=minigbm

# Layers that need scaling go to SurfaceFlinger's client target, the rest to planes. The
# OVL has no scaler: mediatek-drm's plane check refuses any scaled layer (-ERANGE), and
# drm_hwcomposer's planner then composes the whole frame on the GPU. The wallpaper is
# such a layer (a 1920x1920 crop shown at 1536x2048), so home, app drawer, shade and
# recents were composed entirely by RenderEngine, 31 to 49 ms of GPU time a frame.
# With this, only the wallpaper goes to the client target, which SurfaceFlinger reuses
# while the wallpaper does not change (see config_wallpaperMaxScale in
# CappuFrameworksOverlay). Read once when the composer starts (ResourceManager). It
# takes the kernel's "allow framebuffers smaller than 64 pixels" change as well: before
# it the 56-pixel status bar could not get a framebuffer at all, and a GPU-composed
# status bar on top with the wallpaper at the bottom took every layer in between to the
# GPU too (drm_hwcomposer composes one contiguous range of layers on the GPU).
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.scale_with_gpu=1

# The OVL has four layers, and mediatek-drm offers the fourth as a cursor plane, which
# drm_hwcomposer keeps for cursor layers. A tablet without a mouse has none, so frames
# were composed with three planes: with the notification shade open (wallpaper,
# launcher, status bar, shade) the launcher joined the wallpaper in the client target and
# was composed on the GPU each time it changed, 32 ms of GPU time a frame. With this
# (read by a local change to drm_hwcomposer's DrmDisplayPipeline) the cursor plane is a
# fourth overlay plane, the topmost; a mouse pointer, when there is one, is composed like
# any other layer.
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.hwc.drm.cursor_plane_as_overlay=1

# SurfaceFlinger's frame timing as work durations. Without them it uses the legacy phase
# offsets: it wakes 1.1 ms after each vblank and holds what it latched for 15.2 ms, so an
# app frame whose GPU work ends a little after vblank + 1.1 ms waits a whole refresh. In
# a Settings fling 36-44% of the frames finished in that window, which gave a 2-1-1
# cadence (about 45 fps) and 32-36 ms dequeue stalls every third frame. SurfaceFlinger
# commits within 1.9 ms of waking (p99 5.9 ms), so it gets 10.5 ms; apps get 21.8 ms
# (two refreshes less SurfaceFlinger's 10.5 and 1 ms), which keeps their wakeup where it
# is today, at vblank + 1.1 ms, and gives app plus GPU 5 ms more to make the latch. No
# early or earlyGl values: they fall back to these, and SurfaceFlinger counts a reused
# client target as GPU composition, so screens with more layers than the three planes
# run on the earlyGl timing all the time. "service call SurfaceFlinger 1047 i64 <sf> i64
# <early sf> i64 <app>" changes the durations at run time for comparisons.
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.use_phase_offsets_as_durations=1 \
    debug.sf.late.sf.duration=10500000 \
    debug.sf.late.app.duration=21800000

# Display brightness (drm_hwcomposer writes /sys/class/backlight/lcd-backlight). The panel
# backlight, a TI LP8556 in register mode, is linear in light output, but its driver
# (lp855x) sets no scale and sysfs says "unknown"; drm_hwcomposer then applies the HLG curve
# to the framework's brightness, which is linear already: the slider minimum drove 83 of
# 255 and the default setting 102 drove 211. "linear" (read by a local change to
# drm_hwcomposer's SysfsBacklightController) passes the value through, so the 0-255
# setting reaches the backlight as it did on LineageOS 19.1.
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.hwc.drm.backlight_scale=linear

# minigbm's gralloc0 module, for Mesa alone: Mesa's Android buffer glue (u_gralloc) learns
# the planes of a buffer through its "CrOS Gralloc" perform API (hw_get_module("gralloc"),
# which ro.hardware.gralloc points here). The Mesa build has no IMapper backend
# (android-stub), and its fallback cannot describe YUV buffers ("Gralloc doesn't support
# lock_ycbcr"): every NV12 or YV12 import into EGL failed, and SurfaceFlinger aborted on
# the first camera preview frame it had to compose ("Failed to create a valid texture").
PRODUCT_PACKAGES += \
    gralloc.minigbm

# Mesa for the PowerVR (prebuilt, see mesa-prebuilt/): always installed; whether it is
# used is decided at boot (graphics-render.mk).
PRODUCT_SOONG_NAMESPACES += device/xiaomi/cappu_ml/mesa-prebuilt
PRODUCT_PACKAGES += \
    vulkan.powervr \
    libgallium_dri \
    libEGL_mesa \
    libGLESv2_mesa

# 1536x2048 on 7.9 inches is 324 dpi
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=320

# SDR video: decoders report the SMPTE 170M transfer for BT.601 and BT.709 video, and
# SurfaceFlinger converts it to the display's sRGB curve per pixel, in a shader that costs
# the GX6250 about 42 ms per 1080p frame (the composition of one video frame took 70 ms,
# so 1080p30 showed at 12 fps). With this it shows such video as sRGB, as Pixel phones do
# (device/google/gs101 and gs201 set the same): no shader, 27 ms with YV12 and 20 ms with
# NV12 frames, and 1080p30 at full rate.
# Mid-tones of SDR video come out slightly darker than with the conversion (grey 142 is
# 130), screenshots and screen recordings included. HDR (PQ, HLG) is not affected.
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.treat_170m_as_sRGB=1
