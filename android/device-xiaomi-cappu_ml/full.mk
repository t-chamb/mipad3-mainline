#
# What every product with the Android framework gets, whatever draws the pixels.
# HALs are the generic software ones of hardware/interfaces wherever the tablet's own
# hardware has no entry below or in device.mk.
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
# ART heap sizes for 4 GB (MemTotal 3.97 GB): the 2 GB presets keep only 512 KB free after
# a collection (heapminfree), so a small heap fills up again at once and an app collects
# about twice as often, on the same two A72 cores its UI and render threads run on.
$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)

PRODUCT_RUNTIMES := runtime_libart_default
# Compressed APEXes are unpacked to /data on the first boot: 27 packages, two minutes
# of apexd over the bring-up block devices. The system partition has the room.
PRODUCT_COMPRESSED_APEX := false
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false
PRODUCT_CHARACTERISTICS := tablet

# security
PRODUCT_PACKAGES += \
    com.android.hardware.keymint.rust_nonsecure \
    com.android.hardware.gatekeeper.nonsecure
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.keystore.app_attest_key.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.keystore.app_attest_key.xml

# Wi-Fi (BCM4356, brcmfmac): supplicant and access point daemon; wificond does the
# scans. No android.hardware.wifi-service: without a vendor library behind it, it
# registers and then fails to start ("Can not initialize the vendor function pointer
# table"), and the framework gives up on a HAL that is declared but does not start.
# With none declared it works through nl80211 alone.
PRODUCT_PACKAGES += \
    wpa_supplicant \
    hostapd \
    wificond \
    libwpa_client
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    device/xiaomi/cappu_ml/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf
PRODUCT_VENDOR_PROPERTIES += \
    wifi.interface=wlan0
# Wi-Fi verbose logging only when asked for in Developer options (overlay-wifi/): by
# default the Wi-Fi module turns it on in every userdebug build.
PRODUCT_PACKAGES += \
    CappuWifiOverlay

# Bluetooth (the BCM4354A2 core of the BCM4356). The kernel's hci_bcm owns the UART,
# loads the patch RAM and drives the wake lines; the generic AIDL HAL binds hci0's HCI
# user channel (it tries that before any tty) and only passes packets. Its init rc and
# VINTF fragment come with the module. Profiles: only those that need no audio path
# (A2DP, AVRCP, HFP wait for one).
PRODUCT_PACKAGES += \
    android.hardware.bluetooth-service.default
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml
PRODUCT_VENDOR_PROPERTIES += \
    bluetooth.profile.gatt.enabled=true \
    bluetooth.profile.hid.host.enabled=true

# generic software HALs
PRODUCT_PACKAGES += \
    android.hardware.health-service.cappu \
    android.hardware.power-service.example \
    android.hardware.power.stats-service.example \
    com.android.hardware.thermal \
    com.android.hardware.memtrack \
    com.android.hardware.audio \
    android.hardware.drm-service.clearkey

# media: software codecs, and the hardware video decoders and encoders below. There is no
# OMX service, so MediaCodec's persistent input surfaces (createPersistentInputSurface():
# video recording with CameraX, for one) have to come from the AIDL GraphicBufferSource,
# as on the emulators; without this they fail with "Failed to connect to OMX to create
# persistent input surface".
PRODUCT_VENDOR_PROPERTIES += \
    debug.stagefright.c2inputsurface=-1
PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml \
    hardware/interfaces/audio/aidl/default/audio_effects_config.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects_config.xml \
    device/xiaomi/cappu_ml/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/primary_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/bluetooth_with_le_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_with_le_audio_policy_configuration_7_0.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml

# Hardware video decode: the MT8173 decoder (mtk-vcodec-dec) through v4l2_codec2's
# AIDL Codec2 service, with its MT21C output converted to YV12 or NV12 on the CPU (libmt21c,
# device/xiaomi/cappu_ml/mt21c; init.cappu.rc picks the layout for the rendering stack).
# See "Hardware video" in docs/bring-up-log.md of the bring-up notes
# (github.com/t-chamb/mipad3-mainline).
PRODUCT_SOONG_NAMESPACES += external/v4l2_codec2
PRODUCT_PACKAGES += \
    android.hardware.media.c2-service-v4l2 \
    android.hardware.media.c2-extended-seccomp_policy.cappu \
    mt8173_vpu_p.bin \
    mt8173_vpu_d.bin
PRODUCT_PACKAGES_DEBUG += \
    mt21c_test \
    mt21c-tool

# The framework talks to the AIDL Codec2 HAL only with this (vendor API level 34 <
# 202404; HalSelection.cpp defaults to HIDL). It moves the software codecs
# (com.android.media.swcodec) to their AIDL store too, as on cuttlefish and goldfish.
PRODUCT_VENDOR_PROPERTIES += \
    media.c2.hal.selection=aidl

# The kernel these codec settings are for: CAPPU_VCODEC_KERNEL, current (default) or 107.
# The default needs the mtk-vcodec fixes that kernel #108 (7.4.0-rc3-gcf6b4c7e8bac) and
# later carry. Portrait H.264 encoding is chosen at
# boot from the kernel that runs, not here: cappu-venc-probe asks the H.264 encoder for a
# 720x1280 frame, and init.cappu.rc picks media_codecs_portrait.xml (H.264 encoder first,
# can-swap-width-height) where it is taken (#111, 7.4.0-rc3-g72146b556ba4, and later) and
# media_codecs.xml (H.264 encoder after the software one) where it is not (#108), so the
# boot image can be rolled back to #108 on its own. On #107 (7.4.0-rc3-gee58a1b573a9)
# VP9 decodes super frames from cached DMABUF input wrong, H.264 takes one NAL unit per
# OUTPUT buffer while v4l2_codec2 queues whole access units, and the encoders lack the
# drain, EOS and bytesperline fixes. Rolling the boot image back to #107 therefore needs
# a vendor image built with CAPPU_VCODEC_KERNEL=107 as well: VP8 decode only, uncached
# VP9 CAPTURE buffers, no encoders.
CAPPU_VCODEC_KERNEL ?= current

ifeq ($(CAPPU_VCODEC_KERNEL),107)
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.decoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=2 \
    ro.vendor.v4l2_codec2.mt21c.converter=cpu \
    ro.vendor.v4l2_codec2.mt21c.cached_capture=auto
else
# Components. All three decoders need the fixes of #108: VP9 for the super frames, H.264 for
# access units (V4L2Decoder also refuses H.264 on an MT21C decoder unless
# ro.vendor.v4l2_codec2.mt21c.h264=true).
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.decoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.decoder.supported.vp9=true \
    ro.vendor.v4l2_codec2.decoder.supported.h264=true \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=2

# MT21C conversion (V4L2Decoder / Mt21Converter in the v4l2_codec2 patch):
#   mt21c.converter       cpu (default) | none
#   mt21c.cached_capture  auto (default: cached CAPTURE buffers except VP9) | all | none.
#                         "all" from #108 on, where the VP9 show_existing_frame memcpy
#                         (vdec_vp9_if.c) is kept coherent; "auto" on #107.
#                         vendor.v4l2_codec2.mt21c.cached_capture overrides it at run time.
#   mt21c.threads         0 (default) = by resolution, else 1..6
#   mt21c.h264            false (default); true from #108 on (access units)
#   mt21c.output_format   yv12 (default) | nv12; set by init.cappu.rc for the rendering
#                         stack in use (nv12 for the GPU, yv12 for SwiftShader)
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.mt21c.converter=cpu \
    ro.vendor.v4l2_codec2.mt21c.cached_capture=all \
    ro.vendor.v4l2_codec2.mt21c.h264=true

# Hardware video encode: the MT8173 H.264 encoder (VENC, /dev/video3) and VP8 encoder
# (VENC_LT, /dev/video4) through the same service. They need NV12 input buffers with
# per-plane padding, which the patched external/minigbm gives buffers allocated for a
# video encoder. encoder.output_memory=mmap: mtk-vcodec-enc reads and writes the
# bitstream with the CPU (VP8 frame composition, H.264 PPS) through a cached mapping of
# an imported DMABUF; up to #108 without cache maintenance (corrupt VP8), so the bitstream
# goes into the driver's own coherent MMAP buffers and v4l2_codec2 copies it out
# (V4L2Encoder.cpp). From #111 on the kernel syncs the buffer around those accesses and DMABUF
# output is correct there, but MMAP stays: cheaper (VP8 720p 106 against 94 fps, H.264
# 1080p30 16% against 21% of a core) and right on every kernel.
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.encoder.supported.h264=true \
    ro.vendor.v4l2_codec2.encoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=2 \
    ro.vendor.v4l2_codec2.encoder.output_memory=mmap
endif

PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/codec2/media_codecs_v4l2_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_v4l2_c2.xml \
    device/xiaomi/cappu_ml/codec2/media_codecs_v4l2_c2_portrait.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_v4l2_c2_portrait.xml \
    device/xiaomi/cappu_ml/media_codecs_portrait.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_portrait.xml \
    device/xiaomi/cappu_ml/codec2/media_codecs_performance.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_performance.xml
# the codec list by the kernel's H.264 encoder (see CAPPU_VCODEC_KERNEL above)
PRODUCT_PACKAGES += \
    cappu-venc-probe

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/tablet_core_hardware.xml \
    frameworks/native/data/etc/android.software.app_widgets.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.app_widgets.xml \
    frameworks/native/data/etc/android.software.backup.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.backup.xml \
    frameworks/native/data/etc/android.software.device_admin.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.device_admin.xml \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.distinct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.distinct.xml \
    device/xiaomi/cappu_ml/unavailable_features.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/cappu_unavailable_features.xml

# Sensors: accelerometer and gyroscope (BMI160), magnetic field (AK09916), light (CM3232),
# all IIO devices of the mainline kernel, read through sysfs by the HAL in sensors/ (its
# init rc and VINTF fragment come with the module). The overlays turn on automatic
# brightness with the tablet's curve and make automatic rotation the default.
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.cappu \
    CappuFrameworksOverlay \
    CappuSettingsProviderOverlay

# Lights (the HAL is in device.mk): LineageOS drives its battery light, and offers the
# light settings, from what lineage-sdk knows of the LEDs (config_deviceLightCapabilities,
# overlay-lineage-sdk/). The notification light itself is turned on in
# CappuFrameworksOverlay (config_intrusiveNotificationLed).
PRODUCT_PACKAGES += \
    CappuLineageSdkOverlay
# The touch keys below the panel: their actions, and VIRTUAL for the key vibration
# (keylayout/; lineage-sdk learns of the keys from overlay-lineage-sdk/)
PRODUCT_COPY_FILES += \
    device/xiaomi/cappu_ml/keylayout/generic_ft5x06__01_.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/generic_ft5x06__01_.kl
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.sensor.accelerometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.accelerometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.compass.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.compass.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml

DEVICE_MANIFEST_FILE := device/xiaomi/cappu_ml/manifest.xml
