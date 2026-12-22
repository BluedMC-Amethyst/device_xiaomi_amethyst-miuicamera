#!/usr/bin/env -S PYTHONPATH=../../../tools/extract-utils python3
#
# SPDX-FileCopyrightText: 2024 The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

from extract_utils.fixups_blob import (
    blob_fixup,
    blob_fixups_user_type,
)
from extract_utils.fixups_lib import (
    lib_fixups,
    lib_fixups_user_type,
)
from extract_utils.main import (
    ExtractUtils,
    ExtractUtilsModule,
)

from camera_apk_fixup import add_processing_service, restore_unchanged_dex
from camera_apk_source import select_camera_apk
import os

# extract-utils uses git's changed-file list when it applies APK patches.
# Some MiCAM file names contain Unicode, so turn off quoted paths for this
# process and its children only, not in the user's global Git config.
_git_config_count = int(os.environ.get('GIT_CONFIG_COUNT', '0'))
os.environ[f'GIT_CONFIG_KEY_{_git_config_count}'] = 'core.quotepath'
os.environ[f'GIT_CONFIG_VALUE_{_git_config_count}'] = 'false'
os.environ['GIT_CONFIG_COUNT'] = str(_git_config_count + 1)

namespace_imports = [
    'device/xiaomi/amethyst-miuicamera',
]


def lib_fixup_system_suffix(lib: str, partition: str, *args, **kwargs):
    return f'{lib}_{partition}' if partition == 'system' else None


lib_fixups: lib_fixups_user_type = {
    **lib_fixups,
    'vendor.xiaomi.hardware.campostproc@1.0': lib_fixup_system_suffix,
}

blob_fixups: blob_fixups_user_type = {
    'system/priv-app/MiuiCamera/MiuiCamera.apk': blob_fixup()
        .call(select_camera_apk)
        .apktool_patch('patches-6.8')
        .call(restore_unchanged_dex)
        .call(add_processing_service)
        .stripzip(),
    # getANativeWindow() calls Surface::connect(int, const sp<SurfaceListener>&,
    # bool) through vtable slot 0x158. In LineageOS 23.2/24.0 libgui that slot is
    # detachNextBuffer(); connect() is at 0x150. Both JNI libraries carry the
    # same call site (exactly one match each). See README.md.
    'system/lib64/libcamera_algoup_jni.xiaomi.so': blob_fixup()
        .sig_replace('08 AD 40 F9', '08 A9 40 F9'),
    'system/lib64/libcamera_mianode_jni.xiaomi.so': blob_fixup()
        .sig_replace('08 AD 40 F9', '08 A9 40 F9'),
    'system/lib64/libmicampostproc_client.so': blob_fixup()
        .remove_needed('libhidltransport.so'),
}  # fmt: skip


class CameraModule(ExtractUtilsModule):
    def cleanup(self, *args, **kwargs):
        # A full extraction empties the vendor repository. leica/ isn't in the stock
        # dump, and add_processing_service needs it. Dot names survive the cleanup.
        leica = os.path.join(self.vendor_path, 'leica')
        hidden = os.path.join(self.vendor_path, '.leica')
        if not os.path.isdir(leica):
            return super().cleanup(*args, **kwargs)
        os.rename(leica, hidden)
        try:
            super().cleanup(*args, **kwargs)
        finally:
            os.rename(hidden, leica)


module = CameraModule(
    'amethyst-miuicamera',
    'xiaomi',
    blob_fixups=blob_fixups,
    lib_fixups=lib_fixups,
    namespace_imports=namespace_imports,
)

if __name__ == '__main__':
    utils = ExtractUtils.device(module)
    utils.run()
