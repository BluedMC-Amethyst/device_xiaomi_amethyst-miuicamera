# SPDX-License-Identifier: Apache-2.0
"""Compile the small AOSP foreground-service adapter; never ship stub classes.

Adapted from xiaomi-flourite-sm7635/android_device_xiaomi_flourite-miuicamera.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile
from camera_manifest import add_gallery_queries, add_service
from camera_apk_source import pinned_camera_apk, write_unsigned


def preserve_base_payload(base, assembled, output):
    """Only retain apktool output for the three DEX files our patches touch.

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
        if name in ('classes.dex', 'classes4.dex', 'classes5.dex'):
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
    """Fail closed if the pinned 6.7 base changes or is already processed."""
    existing = [name for name in names if re.fullmatch(r'classes\d*\.dex', name)]
    expected = ['classes.dex'] + [f'classes{i}.dex' for i in range(2, 12)]
    if sorted(existing) != sorted(expected):
        raise ValueError('Unexpected MiCAM 6.7 DEX layout; re-audit the APK')
    return 'classes12.dex'


COMPAT_CLASSES = {'AmethystProcessingService.class', 'AmethystGallery.class'}


def add_processing_service(ctx, file, file_path, *args, **kwargs):
    """Compile compat/*.java (the foreground service and the gallery router) into
    classes12.dex and register the service in the binary manifest."""
    from extract_utils.tools import android_root, java_path

    root = Path(android_root)
    sources = sorted((Path(ctx.module_dir) / 'compat').glob('*.java'))
    sdk = root / 'prebuilts/sdk/36/public/android.jar'
    d8 = root / 'prebuilts/r8/r8.jar'
    java = Path(java_path)
    with tempfile.TemporaryDirectory(prefix='amethyst-camera-service-') as temporary:
        stage = Path(temporary)
        classes = stage / 'classes'
        dex = stage / 'dex'
        classes.mkdir()
        dex.mkdir()
        subprocess.run([str(java.with_name('javac')), '-source', '8', '-target', '8',
                        '-classpath', str(sdk), '-d', str(classes)] + [str(s) for s in sources],
                       check=True)
        compiled = sorted(classes.rglob('*.class'))
        if {c.name for c in compiled} != COMPAT_CLASSES or len(compiled) != len(COMPAT_CLASSES):
            raise ValueError('Unexpected compat compiler output')
        subprocess.run([str(java), '-cp', str(d8), 'com.android.tools.r8.D8',
                        '--min-api', '34', '--lib', str(sdk), '--output', str(dex)]
                       + [str(c) for c in compiled], check=True)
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
        # No replacement until compilation and manifest validation succeed.
        shutil.copyfile(rebuilt, file_path)
