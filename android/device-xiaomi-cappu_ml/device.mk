#
# Common to every product for the Mi Pad 3 on a mainline kernel.
#

PRODUCT_SHIPPING_API_LEVEL := 34


TARGET_HARDWARE := cappu

# The kernel is built outside this tree and put in front of the ramdisk by the boot
# image packer of the bring-up tools (stock LK wants an Android boot image, header
# version 0, with the device tree appended to a gzipped kernel).

# fstab: first-stage copy in the ramdisk, second-stage copy on vendor
PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/fstab.cappu:$(TARGET_COPY_OUT_RAMDISK)/first_stage_ramdisk/fstab.cappu \
    device/xiaomi/cappu_ml/fstab.cappu:$(TARGET_COPY_OUT_RAMDISK)/fstab.cappu \
    device/xiaomi/cappu_ml/fstab.cappu:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.cappu \
    device/xiaomi/cappu_ml/init.cappu.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.cappu.rc \
    device/xiaomi/cappu_ml/ueventd.cappu.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc

PRODUCT_VENDOR_PROPERTIES += \
    persist.sys.zram_enabled=1 \
    ro.soc.manufacturer=MediaTek \
    ro.soc.model=MT8176

# adb over the USB network link to the host (see init.cappu.rc)
PRODUCT_VENDOR_PROPERTIES += \
    service.adb.tcp.port=5555

# Mainline has had no ashmem since 5.18. libcutils only moves to memfd by itself from
# vendor API level 202604 on (and only with the memfd_class SELinux capability), and
# system_server dies at once without either ("Failed to create ashmem").
PRODUCT_VENDOR_PROPERTIES += \
    sys.use_memfd=true

# Not a GPU for the full set of effects: with this, HWUI does the overscroll stretch
# as a plain scale instead of a per-pixel shader, which alone took 44 ms of a GX6250's
# time per frame at this resolution (11 ms without).
PRODUCT_VENDOR_PROPERTIES += \
    ro.config.avoid_gfx_accel=true

PRODUCT_MAX_PAGE_SIZE_SUPPORTED := 4096
