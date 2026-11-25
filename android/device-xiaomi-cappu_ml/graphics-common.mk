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
