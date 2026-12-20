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
