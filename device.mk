#
# Copyright (C) 2023 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Inherit from the proprietary version
$(call inherit-product, vendor/xiaomi/amethyst-miuicamera/amethyst-miuicamera-vendor.mk)

# Camera 6.8 (EXTRACT_ONLY in proprietary-files.txt, declared in Android.bp)
PRODUCT_PACKAGES += \
    MiuiCamera \
    MiuiCameraIconOverlay

# Leica Essential's looks (the mode stays hidden without them)
$(call inherit-product-if-exists, vendor/xiaomi/amethyst-miuicamera/leica/leica.mk)

# Watermark file sync (vendor MiSys service)
PRODUCT_PACKAGES += \
    vendor.xiaomi.hardware.misys-service.amethyst

# Default grants: keep camera/microphone/media revocable
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/default-permissions-miuicamera.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/default-permissions/default-permissions-miuicamera.xml

# Public libraries
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/public.libraries-xiaomi.txt:$(TARGET_COPY_OUT_SYSTEM)/etc/public.libraries-xiaomi.txt

# Priv-app permission
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/privapp-permissions-miuicamera.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/permissions/privapp-permissions-miuicamera.xml

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += \
    $(LOCAL_PATH)

# Sysconfig
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/miuicamera-hiddenapi-package-allowlist.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/sysconfig/miuicamera-hiddenapi-package-allowlist.xml
