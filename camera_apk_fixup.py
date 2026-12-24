# SPDX-License-Identifier: Apache-2.0
"""Compile the small AOSP foreground-service adapter; never ship stub classes.

Adapted from xiaomi-flourite-sm7635/android_device_xiaomi_flourite-miuicamera.
"""
from pathlib import Path
import hashlib
import re
import shutil
import subprocess
import tempfile
import zipfile
from camera_manifest import add_gallery_queries, add_service
from camera_apk_source import pinned_camera_apk, write_unsigned


# The DEX files patches-6.8 touches (smali, smali_classes2/3/4/5/8/10). Every other
# DEX, and every non-code entry, comes back from the pinned base unchanged.
PATCHED_DEX = {'classes.dex', 'classes2.dex', 'classes3.dex', 'classes4.dex',
               'classes5.dex', 'classes8.dex', 'classes10.dex'}


def preserve_base_payload(base, assembled, output):
    """Only retain apktool output for the DEX files our patches touch.

    apktool does not carry META-INF metadata (licences, build metadata) through
    a rebuild unless told to; how much it keeps depends on its version. Those
    entries come back from the base unchanged. Any other added or missing entry
    is an error.
    """
    processing_dex_name(base.namelist())
    processing_dex_name(assembled.namelist())
    base_names = set(base.namelist())
    assembled_names = set(assembled.namelist())
    dropped = base_names - assembled_names
    if assembled_names - base_names or any(not n.startswith('META-INF/') for n in dropped):
        raise ValueError('Unexpected entries after MiCAM reassembly')
    for entry in base.infolist():
        name = entry.filename
        before = base.read(entry)
        after = before if name in dropped else assembled.read(name)
        if name in PATCHED_DEX:
            contents = after
        else:
            if not re.fullmatch(r'classes\d*\.dex', name) and before != after:
                raise ValueError(f'Unexpected non-code change after MiCAM reassembly: {name}')
            contents = before
        output.writestr(entry, contents)


def restore_unchanged_dex(ctx, file, file_path, *args, **kwargs):
    source = pinned_camera_apk()
    with tempfile.TemporaryDirectory(prefix='amethyst-camera-dex-') as temporary:
        restored = Path(temporary) / 'MiuiCamera.apk'
        unsigned = Path(temporary) / 'base.apk'
        write_unsigned(source, unsigned)
        with zipfile.ZipFile(unsigned) as base, zipfile.ZipFile(file_path) as assembled:
            with zipfile.ZipFile(restored, 'w') as output:
                preserve_base_payload(base, assembled, output)
        shutil.copyfile(restored, file_path)


def processing_dex_name(names):
    """Fail closed if the pinned 6.8 base changes or is already processed."""
    existing = [name for name in names if re.fullmatch(r'classes\d*\.dex', name)]
    expected = ['classes.dex'] + [f'classes{i}.dex' for i in range(2, 11)]
    if sorted(existing) != sorted(expected):
        raise ValueError('Unexpected MiCAM 6.8 DEX layout; re-audit the APK')
    return 'classes11.dex'


# Our own adapters, plus houji-miuicamera-port's helpers (MIT, see
# compat/dev/spundone/xcam17) that patches 0009-0016 call.
COMPAT_CLASSES = {
    'com/xiaomi/camera/mivi/AmethystProcessingService.class',
    'com/xiaomi/camera/mivi/AmethystGallery.class',
    'com/xiaomi/camera/mivi/AmethystLeica.class',
    'com/xiaomi/camera/mivi/AmethystSharpness.class',
    'com/codex/leicaapp/MadridLegendary.class',
}
COMPAT_HELPER_PACKAGE = 'dev/spundone/xcam17/aosp/'
COMPAT_HELPERS = {'AnnexBVideo', 'CameraHaptics', 'ClientName', 'HeifGainMap', 'Log', 'Modes',
                  'Photo', 'StyleAdjust', 'UltraHdrJpeg', 'Video'}


# Leica Essential's filter (patch 0021), from the vendor repository's leica/jni. The APK
# already has the libc++_shared.so both need.
LEICA_JNI_DIR = 'vendor/xiaomi/amethyst-miuicamera/leica/jni'
LEICA_JNI = {
    'libm9base.so': '457a099b5a276aaf3f56bc6529a9286e18498e1f197c4b9b6c2c3b498401dd71',
    'libmadridlegend.so': 'f0f1268219ff8ba58afb1bdf68ac97c9afa8d23257083acf14e3421b70d014b5',
}


def leica_jni(root):
    libraries = {}
    for name, digest in LEICA_JNI.items():
        payload = (Path(root) / LEICA_JNI_DIR / name).read_bytes()
        if hashlib.sha256(payload).hexdigest() != digest:
            raise ValueError(f'Unexpected {name} in {LEICA_JNI_DIR}')
        libraries[f'lib/arm64-v8a/{name}'] = payload
    return libraries


def check_compat_classes(compiled):
    names = {c.as_posix() for c in compiled}
    helpers = {n for n in names if n.startswith(COMPAT_HELPER_PACKAGE)}
    outer = {n[len(COMPAT_HELPER_PACKAGE):-len('.class')].split('$')[0] for n in helpers}
    if names - helpers != COMPAT_CLASSES or outer != COMPAT_HELPERS or any('/' in n[len(COMPAT_HELPER_PACKAGE):] for n in helpers):
        raise ValueError('Unexpected compat compiler output')


def add_processing_service(ctx, file, file_path, *args, **kwargs):
    """Compile compat/**/*.java (the foreground service, the gallery router and the
    houji helpers) into classes11.dex, register the service in the binary manifest and add Leica
    Essential's JNI libraries."""
    from extract_utils.tools import android_root, java_path

    root = Path(android_root)
    sources = sorted((Path(ctx.module_dir) / 'compat').rglob('*.java'))
    sdk = root / 'prebuilts/sdk/36/public/android.jar'
    d8 = root / 'prebuilts/r8/r8.jar'
    java = Path(java_path)
    libraries = leica_jni(root)
    with tempfile.TemporaryDirectory(prefix='amethyst-camera-service-') as temporary:
        stage = Path(temporary)
        classes = stage / 'classes'
        dex = stage / 'dex'
        classes.mkdir()
        dex.mkdir()
        subprocess.run([str(java.with_name('javac')), '-source', '8', '-target', '8',
                        '-classpath', str(sdk), '-d', str(classes)] + [str(s) for s in sources],
                       check=True)
        compiled = sorted(c.relative_to(classes) for c in classes.rglob('*.class'))
        check_compat_classes(compiled)
        subprocess.run([str(java), '-cp', str(d8), 'com.android.tools.r8.D8',
                        '--min-api', '34', '--lib', str(sdk), '--output', str(dex)]
                       + [str(classes / c) for c in compiled], check=True)
        payload = (dex / 'classes.dex').read_bytes()
        rebuilt = stage / 'MiuiCamera.apk'
        with zipfile.ZipFile(file_path) as apk:
            service_dex = processing_dex_name(apk.namelist())
            manifest = add_gallery_queries(add_service(apk.read('AndroidManifest.xml')))
            with zipfile.ZipFile(rebuilt, 'w') as output:
                for entry in apk.infolist():
                    contents = manifest if entry.filename == 'AndroidManifest.xml' else apk.read(entry)
                    output.writestr(entry, contents)
                output.writestr(service_dex, payload, compress_type=zipfile.ZIP_DEFLATED)
                for name, library in libraries.items():
                    # Stored, like the APK's own libraries.
                    output.writestr(name, library, compress_type=zipfile.ZIP_STORED)
        # No replacement until compilation and manifest validation succeed.
        shutil.copyfile(rebuilt, file_path)
