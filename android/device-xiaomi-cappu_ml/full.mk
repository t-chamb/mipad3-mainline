#
# What every product with the Android framework gets, whatever draws the pixels.
# HALs are the generic software ones of hardware/interfaces until the tablet's own
# hardware is wired up (audio, sensors, lights, vibrator are stubs for now).
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
$(call inherit-product, frameworks/native/build/tablet-7in-xhdpi-2048-dalvik-heap.mk)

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
    android.hardware.health-service.example \
    android.hardware.power-service.example \
    android.hardware.power.stats-service.example \
    com.android.hardware.thermal \
    com.android.hardware.memtrack \
    com.android.hardware.audio \
    android.hardware.drm-service.clearkey

# media: software codecs only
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

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/tablet_core_hardware.xml \
    frameworks/native/data/etc/android.software.app_widgets.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.app_widgets.xml \
    frameworks/native/data/etc/android.software.backup.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.backup.xml \
    frameworks/native/data/etc/android.software.device_admin.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.device_admin.xml \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.distinct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.distinct.xml \
    device/xiaomi/cappu_ml/unavailable_features.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/cappu_unavailable_features.xml

DEVICE_MANIFEST_FILE := device/xiaomi/cappu_ml/manifest.xml
