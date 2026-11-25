#
# Xiaomi Mi Pad 3 (cappu) on a mainline kernel: the smallest Android that boots.
# No zygote, no framework: init, the service managers, logd, adbd, vold, a shell.
# For bringing up the boot path before anything with a screen.
#
# The product list follows AOSP's device/linaro/dragonboard (mini.mk) and
# device/generic/goldfish/fvpbase/minimal_system.mk.
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/core_no_zygote.mk)
$(call inherit-product, device/xiaomi/cappu_ml/minimal_system.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/runtime_libart.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)

PRODUCT_PACKAGES += \
    android.hidl.allocator@1.0-service \
    android.system.suspend-service \
    com.android.i18n \
    com.android.runtime \
    keystore2 \
    init_vendor \
    libstatshidl \
    selinux_policy_nonsystem \
    system_compatibility_matrix.xml \
    system_manifest.xml \
    tune2fs \
    vdc \
    vendor_compatibility_matrix.xml \
    vendor_manifest.xml

DEVICE_MANIFEST_FILE := device/xiaomi/cappu_ml/manifest-mini.xml

# As vendor/lineage/config/common.mk does; this product does not inherit it, and
# hardware/lineage/compat carries the same prebuilts.
PRODUCT_SOURCE_ROOT_DIRS += -prebuilts/misc/protobuf_vendorcompat

$(call inherit-product, device/xiaomi/cappu_ml/device.mk)

PRODUCT_NAME := cappu_ml_mini
PRODUCT_DEVICE := cappu_ml
PRODUCT_BRAND := Xiaomi
PRODUCT_MODEL := Mi Pad 3 (mainline)
PRODUCT_MANUFACTURER := Xiaomi
