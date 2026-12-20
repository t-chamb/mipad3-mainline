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

# keeps the Ethernet service off the gadget's own network interface (usb0)
PRODUCT_PACKAGES += \
    CappuConnectivityOverlay

# sets the Bluetooth controller's address at boot (service cappu-btaddr in init.cappu.rc)
PRODUCT_PACKAGES += \
    cappu-btaddr

PRODUCT_VENDOR_PROPERTIES += \
    persist.sys.zram_enabled=1 \
    ro.soc.manufacturer=MediaTek \
    ro.soc.model=MT8176

# adb over the USB network link to the host (see init.cappu.rc)
PRODUCT_VENDOR_PROPERTIES += \
    service.adb.tcp.port=5555

# USB host. The USB-C port changes role in the kernel (the TUSB320's ID line, see the
# board's device tree); what Android needs on top is only this feature: with it
# UsbService starts UsbHostManager, which watches /dev/bus/usb by itself (no USB HAL,
# and none is declared: the gadget stays with the boot helper, see init.cappu.rc).
# USB sticks are vold's (voldmanaged in fstab.cappu); keyboards and mice are input
# devices of the kernel's HID drivers.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml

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

# Sound card (MT8173 AFE, RT5659, two TFA9891) through the generic AIDL audio HAL: the
# primary module of the audio policy for the card's one rate and its PCM devices
# (included from audio/audio_policy_configuration.xml), the boot-time mixer setup the
# HAL does not do, and the tinyalsa tools for bring-up.
PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/audio/cappu_primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/cappu_primary_audio_policy_configuration.xml \
    device/xiaomi/cappu_ml/audio/cappu-audio-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/cappu-audio-setup.sh

PRODUCT_PACKAGES += \
    tinymix.vendor \
    tinyplay.vendor \
    tinycap.vendor \
    tinypcminfo.vendor

# Cameras: upstream libcamera (hardware/libcamera: simple pipeline, CPU software ISP)
# behind the LineageOS AIDL camera provider, which loads the HAL named by
# ro.hardware.camera (camera.libcamera). The software ISP's IPA is not signed and runs
# in its proxy process (softisp_ipa_proxy, sepolicy/hal_camera_ipa.te). camera_hal.yaml
# is mandatory for the HAL's internal cameras. The rear camera has no autofocus yet
# (no VCM driver), so it is android.hardware.camera and not .autofocus; there is no
# .full, .raw or .concurrent (LIMITED at best, and both cameras share CAMSV0).
PRODUCT_SOONG_NAMESPACES += hardware/libcamera
PRODUCT_PACKAGES += \
    android.hardware.camera.provider-service.lineage \
    camera.libcamera \
    ipa_softisp \
    softisp_ipa_proxy \
    libcamera_softisp_tuning
PRODUCT_PACKAGES_DEBUG += \
    cam
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.camera=libcamera
# The provider's metadata queue sizes, set to its own defaults (1 MiB): unset, it falls
# back to the legacy ro.camera.{req,res}.fmq.size, which have no property context on the
# vendor side (default_prop, an SELinux denial on every camera open).
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.camera.req.fmq.size=1048576 \
    ro.vendor.camera.res.fmq.size=1048576
PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/camera/camera_hal.yaml:$(TARGET_COPY_OUT_VENDOR)/etc/libcamera/camera_hal.yaml \
    device/xiaomi/cappu_ml/camera/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    frameworks/native/data/etc/android.hardware.camera.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml

# Lights: the notification LED (KTD2026, white:status) and the key backlight
# (button-backlight), through LineageOS's sysfs lights HAL
PRODUCT_PACKAGES += \
    android.hardware.light-service.lineage
