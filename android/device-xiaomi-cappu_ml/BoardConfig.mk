#
# Xiaomi Mi Pad 3 (cappu), MediaTek MT8176: 4x Cortex-A53, 2x Cortex-A72, 64-bit only.
#

TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-a
TARGET_CPU_VARIANT := cortex-a53
TARGET_CPU_ABI := arm64-v8a

TARGET_BOOTLOADER_BOARD_NAME := cappu
TARGET_BOARD_PLATFORM := mt8173
TARGET_NO_BOOTLOADER := true
# kernel and boot image are put together outside this tree
TARGET_NO_KERNEL := true
TARGET_NO_RECOVERY := true

# Plain partitions, no super, no A/B, no verified boot: the images are served to the
# tablet as network block devices during bring-up, one image per device.
BOARD_FLASH_BLOCK_SIZE := 4096
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 6442450944
TARGET_COPY_OUT_VENDOR := vendor
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_VENDORIMAGE_PARTITION_SIZE := 1073741824
TARGET_COPY_OUT_PRODUCT := system/product
TARGET_COPY_OUT_SYSTEM_EXT := system/system_ext
TARGET_USERIMAGES_USE_EXT4 := true
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_USERDATAIMAGE_PARTITION_SIZE := 4294967296
# aconfig keeps its flag storage on /metadata, and creates it in early-init: without
# the partition every flag lookup of the framework fails and system_server dies in
# AdvancedProtectionService ("Invalid feature flag").
BOARD_USES_METADATA_PARTITION := true
BOARD_AVB_ENABLE := false
AB_OTA_UPDATER := false

PRODUCT_FULL_TREBLE := true
BOARD_VNDK_VERSION := current

BOARD_SEPOLICY_DIRS += device/xiaomi/cappu_ml/sepolicy

BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true

# Wi-Fi: the mainline brcmfmac driver through nl80211, no vendor HAL (see full.mk). The
# driver is built in and loads its firmware before /vendor is there, so there are no
# module or firmware paths to give.
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_HOSTAPD_DRIVER := NL80211
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true

# graphics: drm_hwcomposer on the mediatek-drm KMS device
BOARD_USES_DRM_HWCOMPOSER := true
TARGET_USES_HWC2 := true

ifeq ($(HOST_OS),linux)
  ifeq ($(WITH_DEXPREOPT),)
    WITH_DEXPREOPT := true
    WITH_DEXPREOPT_PIC := true
  endif
endif
