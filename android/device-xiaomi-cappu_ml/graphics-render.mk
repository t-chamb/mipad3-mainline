#
# Rendering. Two complete stacks are installed, and init.cappu.rc picks one at boot from
# the property persist.vendor.cappu.gfx (set it with adb, then reboot):
#
#   gpu   Mesa: the PowerVR Vulkan driver, and GLES through zink on top of it
#         (prebuilt, see mesa-prebuilt/ and graphics-common.mk)
#   swr   ANGLE for GLES on SwiftShader's Vulkan ("pastel"): slow, but it needs nothing
#         from the GPU. The default, and the way back when the other one does not start.
#
# The choice is a matter of read-only properties (ro.hardware.egl, ro.hardware.vulkan),
# so they are set by init, once, and not in build.prop: a property file would fix them
# for the life of the image, and bring-up needs to go back and forth.
#

PRODUCT_REQUIRES_INSECURE_EXECMEM_FOR_SWIFTSHADER := true

PRODUCT_PACKAGES += \
    libEGL_angle \
    libGLESv1_CM_angle \
    libGLESv2_angle \
    vulkan.pastel

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_1.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml

TARGET_USES_VULKAN := true
