#
# Copyright (C) 2023 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Inherit from the proprietary version
include vendor/xiaomi/amethyst-miuicamera/BoardConfigVendor.mk

MIUICAMERA_PATH := device/xiaomi/amethyst-miuicamera

# MiSys (watermark file sync): the device manifest entry ships with the
# service (vintf_fragments); the framework matrix has to list it too.
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += $(MIUICAMERA_PATH)/misys/framework_compatibility_matrix.xml

# Properties
TARGET_SYSTEM_PROP += $(MIUICAMERA_PATH)/system.prop

# Sepolicy
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += $(MIUICAMERA_PATH)/sepolicy/private
BOARD_VENDOR_SEPOLICY_DIRS += $(MIUICAMERA_PATH)/sepolicy/vendor

# Leica Essential: M3's grain helper must be executable
ifneq ($(wildcard vendor/xiaomi/amethyst-miuicamera/leica/config.fs),)
TARGET_FS_CONFIG_GEN += vendor/xiaomi/amethyst-miuicamera/leica/config.fs
endif
