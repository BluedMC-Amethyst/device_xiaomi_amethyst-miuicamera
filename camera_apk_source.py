# SPDX-FileCopyrightText: 2026 The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
"""Select the audited Camera 6.7 APK separately from amethyst's stock blobs.

Adapted from xiaomi-flourite-sm7635/android_device_xiaomi_flourite-miuicamera.
amethyst ships no 6.7 app in its own firmware, so extraction takes the APK from
AMETHYST_MIUI_CAMERA_APK and only accepts known 6.7.000070.0 builds.

Known copies carry different v1 signatures. apktool drops the signature when it
rebuilds the APK, and android_app_import re-signs with the platform key anyway.
Remove the v1 signature files here, so the base and the rebuilt APK have the
same entries. All other entries stay byte-for-byte unchanged.
"""
import hashlib
import os
from pathlib import Path
import re
import shutil
import tempfile
import zipfile

BASE_VERSION = '6.7.000070.0'
BASE_ENV = 'AMETHYST_MIUI_CAMERA_APK'
KNOWN_SHA256 = {
    # com.android.camera_6.7.000070.0_MemeOSUpdates.com.apk (v1-signed)
    'c7e266965591aef896026a2eccb9c15e4ed38edfc9507754360b6e11f2677dfd',
    # Base pinned by flourite: Digimend-X-Rodin rodin-miuicamera at
    # d92111308ba4bf74ad6cf332372add6399b8800b, .part00-.part08 joined.
    '259c761925d1be2ce6d5cbbc3986042dbaaf3c5476c88cbc358aab85f70c20e1',
}
_V1_SIGNATURE = re.compile(r'META-INF/(MANIFEST\.MF|[^/]+\.(SF|RSA|DSA|EC))')


def pinned_camera_apk():
    source = os.environ.get(BASE_ENV)
    if not source:
        raise ValueError(f'Set {BASE_ENV} to an unmodified {BASE_VERSION} APK; see README.md')
    source = Path(source)
    with source.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if digest not in KNOWN_SHA256:
        raise ValueError(f'Unexpected {BASE_VERSION} APK SHA-256: {digest}; '
                         f'expected one of {sorted(KNOWN_SHA256)}')
    return source


def write_unsigned(source, destination):
    """Copy the APK without its v1 signature (the v2+ block is dropped as well)."""
    with zipfile.ZipFile(source) as apk, zipfile.ZipFile(destination, 'w') as output:
        for entry in apk.infolist():
            if not _V1_SIGNATURE.fullmatch(entry.filename):
                output.writestr(entry, apk.read(entry))


def select_camera_apk(ctx, file, file_path, *args, **kwargs):
    source = pinned_camera_apk()
    with tempfile.TemporaryDirectory(prefix='amethyst-camera-src-') as temporary:
        unsigned = Path(temporary) / 'MiuiCamera.apk'
        write_unsigned(source, unsigned)
        shutil.copyfile(unsigned, file_path)
