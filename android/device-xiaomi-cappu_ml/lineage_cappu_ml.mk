#
# LineageOS for the Xiaomi Mi Pad 3 (cappu) on a mainline kernel.
#
# Rendered by the GPU or in software, chosen at boot (graphics-render.mk). Modelled on
# device/linaro/dragonboard.
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit_only.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)

# Bring-up: adb without the authorisation dialog (there is no way to answer it until the
# UI and touch work). With LineageOS this also keeps userdebug debuggable, which is what
# makes adb the default USB configuration and so starts adbd at all.
WITH_ADB_INSECURE := true

TARGET_SCREEN_WIDTH := 1536
TARGET_SCREEN_HEIGHT := 2048
$(call inherit-product, vendor/lineage/config/common_full_tablet_wifionly.mk)

# Google apps, when their tree is there (MindTheGapps, vendor/gapps, branch cinnamonbun:
# what the LineageOS wiki pairs with LineageOS 24). WITH_GMS=false builds without.
ifneq ($(WITH_GMS),false)
ifneq ($(wildcard vendor/gapps/arm64/arm64-vendor.mk),)
$(call inherit-product, vendor/gapps/arm64/arm64-vendor.mk)
endif
endif

$(call inherit-product, device/xiaomi/cappu_ml/full.mk)
$(call inherit-product, device/xiaomi/cappu_ml/graphics-common.mk)
$(call inherit-product, device/xiaomi/cappu_ml/graphics-render.mk)
$(call inherit-product, device/xiaomi/cappu_ml/device.mk)

PRODUCT_NAME := lineage_cappu_ml
PRODUCT_DEVICE := cappu_ml
PRODUCT_BRAND := Xiaomi
PRODUCT_MODEL := Mi Pad 3
PRODUCT_MANUFACTURER := Xiaomi
