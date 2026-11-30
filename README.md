# Xiaomi Camera 6.7 for amethyst

LineageOS 24 / Evolution X integration of Camera **6.7.000070.0** for
amethyst (Redmi Note 14 Pro 5G, SM7635). Native libraries come from amethyst's
stock `system_ext`.

Place this repository at `device/xiaomi/amethyst-miuicamera` and the matching
vendor repository at `vendor/xiaomi/amethyst-miuicamera`. The amethyst device
tree includes both when they are present (`device.mk` inherits `device.mk`,
`BoardConfig.mk` includes `BoardConfig.mk`).

## Watermarks are intentionally unsupported

Camera 6.7 passes watermark images and layouts to the vendor MIVI pipeline
through Xiaomi's MiSys common service (`vendor.xiaomi.hardware.misys.common`,
from `hypsys_vendor`). amethyst does not ship MiSys, and this port does not
add MiSys services, libraries, permissions or SELinux policy for watermarks.
Instead, watermarks are switched off in the app (patches 0005-0008):

* no watermark is drawn on photos or videos, whatever the saved preferences,
  intents or cloud defaults say;
* the watermark entries are gone from Settings > Photo, Settings > Video and
  the top-bar menu, and the AI Watermark mode is not offered;
* no watermark data is generated or sent to MIVI, at startup or at capture.

What was checked:

* **Is watermark generation invoked while watermarks are off?** At capture
  time, no. The MIVI watermark tag (`ja/d`, `Pp/c`) is built for every MIVI
  capture, but it renders and writes data only when a watermark type bit is
  set (`mType != 0`), and every type bit comes from `Rg/L.g()`, now always
  false. At startup, yes: `initCloudWatermarkData` pushed every watermark
  asset and a layout JSON to MIVI through MiSys on each launch. Patch 0008
  stops that.
* **Can missing MiSys crash startup, capture or post-processing?** No. The
  AIDL client (`zn/b`) gets the service with `waitForDeclaredService`, which
  returns null straight away when no VINTF entry exists. Every client method
  null-checks and returns false/null, and every caller handles that. The
  HIDL client (`zn/a`) catches the lookup failure. The other MiSys users (LUT
  filter export, MIVI info provider) fail the same graceful way and do not
  block capture.

Local watermark assets are still copied into app storage at startup, because
settings code reads them. They are never sent anywhere.

## Why this works on amethyst

* The app picks its device profile by reflection:
  `com.mi.device.` + `Build.DEVICE` with the first letter capitalised. On
  amethyst that loads the native `com.mi.device.Amethyst` profile, which
  extends `redmi.CommonNote`. No profile spoofing is needed.
* `CommonNote` already lists Night (mode `0xad`), and its super-night check
  (`Z6()`) is already true. So flourite's Night patches (their 0005 profile
  hunk and 0007) are not needed and are not applied.
* JNI coverage: every native method `MiCamAlgoInterfaceJNI` and `MiaNodeJNI`
  declare is exported by amethyst's libraries. The only exception is
  `MiCamAlgoInterfaceJNI.dumpGcov`, a coverage debug hook.
  `libcamera_algoup_jni` is the same build as flourite's OS3.0.306 library
  (GNU build ID `4186ace3…`). `libcamera_mianode_jni` is a different build
  (`60286d12…`, flourite has `1f42c0cd…`) with identical JNI exports.

## Native library fixups

Both JNI libraries contain `getANativeWindow()`, which calls
`Surface::connect(int, const sp<SurfaceListener>&, bool)` through vtable
slot `0x158`. In LineageOS 23.2 and 24.0 `Surface.h` that slot is
`detachNextBuffer()`. `connect()` is at `0x150`. `extract-files.py`
therefore rewrites `ldr x8, [x8, #0x158]` to `#0x150` (`08 AD 40 F9` ->
`08 A9 40 F9`, exactly one match per library) in **both** libraries. Earlier
trees patched only `libcamera_algoup_jni`.

Also checked against lineage-24.0:

* `connect()` gained two defaulted `bool` parameters
  (`needsAcquiredNotify`, `needsDroppedNotify`). The prebuilt caller leaves
  them unset. That is harmless: the listener's callbacks are no-ops, and
  libgui only forwards those notifications when the listener asks for them.
* All other imported `android::` symbols (`lockImageFromBuffer`,
  `CameraMetadata::getTagFromName/getAndLock/unlock`,
  `VendorTagDescriptorCache`, `AHardwareBuffer_*`) exist with the same
  mangling.
* `libgui_shim_miuicamera` has been removed. It only defined
  `BnProducerListener::onBufferDetached(int)`, which none of these libraries
  imports.
* `libmicampostproc_client` keeps its `remove_needed('libhidltransport.so')`.
  The app reaches campostproc through Java `HwBinder` and does not load this
  library.

The committed `libcamera_algoup_jni.xiaomi.so` is byte-identical to stock +
the fixups above. `libcamera_mianode_jni.xiaomi.so` was produced from the
previously committed blob by dropping the shim `DT_NEEDED` with patchelf and
applying the same `sig_replace`. The next extraction from a stock dump replaces
it with the canonical bytes.

## Extraction

Set `AMETHYST_MIUI_CAMERA_APK` to an unmodified 6.7.000070.0 APK, then run
`extract-files.py` against an amethyst stock dump:

```
export AMETHYST_MIUI_CAMERA_APK=/path/to/com.android.camera_6.7.000070.0.apk
./extract-files.py /path/to/amethyst-dump
```

To only regenerate the vendor makefiles from `proprietary-files.txt` and the
blobs already in the vendor repository:

```
./extract-files.py --regenerate_makefiles
```

The vendor `Android.bp`, `Android.mk`, `BoardConfigVendor.mk` and
`amethyst-miuicamera-vendor.mk` are exactly what lineage-24.0 extract-utils
generates. Do not edit them by hand.

Accepted SHA-256 values (see `camera_apk_source.py`):

| APK | SHA-256 |
| --- | --- |
| `com.android.camera_6.7.000070.0_MemeOSUpdates.com.apk` | `c7e266965591aef896026a2eccb9c15e4ed38edfc9507754360b6e11f2677dfd` |
| Rodin base pinned by flourite (`d9211130`, parts 00-08) | `259c761925d1be2ce6d5cbbc3986042dbaaf3c5476c88cbc358aab85f70c20e1` |

The extractor:

1. drops the APK's v1 signature (the platform key re-signs the app at build time),
2. applies `patches-6.7` with apktool,
3. restores every entry except `classes.dex`, `classes4.dex`, `classes5.dex`
   and the manifest byte-for-byte from the base APK,
4. compiles `compat/*.java` (`AmethystProcessingService`, the MIVI foreground
   service, and `AmethystGallery`, the gallery router) into `classes12.dex`,
   registers the service, and adds `<queries>` for `VIEW image/*` and
   `VIEW video/*` to the binary manifest, without rebuilding resources.

The vendor repository stores the result as `MiuiCamera.part_*` (26214400-byte
chunks, marked binary in `.gitattributes`). `vendorsetup.sh` joins them when
`MiuiCamera.apk` is missing or older than any part. The current parts join
to SHA-256 `b3d08386aba5b474b4b7c381eeadb23bd8b73f01bf8d56c4308d15d611ed00ab`.
`MiuiCamera.apk` itself is declared in this repository's `Android.bp` (via
the `MiuiCamera-amethyst-apk` filegroup) because it is `EXTRACT_ONLY`.

### CameraExtensionsProxy

Xiaomi's `com.android.cameraextensions` replaces AOSP's
`CameraExtensionsProxy`. Both use the same package name and the same
`system/app/CameraExtensionsProxy` install path, so the Xiaomi copy is listed
under its own name with `OVERRIDES=CameraExtensionsProxy`. extract-utils then
generates `CameraExtensionsProxyXiaomi` (`certificate: "platform"`,
`overrides: ["CameraExtensionsProxy"]`), and the AOSP module from
`handheld_system.mk` is dropped from the product. The source path in
`proprietary-files.txt` assumes the stock location
`system/app/CameraExtensionsProxy/`. Check it against the dump on the next
full extraction.

## Patches (`patches-6.7`)

Each patch carries its own rationale in its header.

| Patch | Purpose | Source |
| --- | --- | --- |
| 0001 | Enumerate vendor camera keys when not on HyperOS | flourite 0003 |
| 0002 | Keep pending MIVI captures in a camera foreground service; ignore stale image-reader callbacks | flourite 0004 |
| 0003 | Turn video tracking on by default when the HAL supports it | generic part of flourite 0005 |
| 0004 | Release the temporary brightness boost with `NaN` on AOSP | flourite 0006 |
| 0005 | Watermarks off at the source: `Rg/L.g()` and the westcoast check `z.S0()` always return false | amethyst |
| 0006 | Hide watermark entries in Settings > Photo / Video and the top-bar menu (`s2/j0`) | amethyst |
| 0007 | Hide the AI Watermark mode; AI watermark is never enabled (`w2/a.i()`) | amethyst |
| 0008 | Do not copy watermark assets or layout to MIVI via MiSys at startup (`watermark/a.m0()/n0()`) | amethyst |
| 0009 | Short film (Vlog Pro, mode 219) under More, in the standard session | amethyst, after houji-miuicamera-port |
| 0010 | Open photos in any gallery when MIUI Gallery is not installed | amethyst, idea from onyx-miuicamera |
| 0011 | Hide the untranslated "权限受限，请联系研发" (permission restricted, contact R&D) developer toast | amethyst |
| 0012 | Offer 1080p 60 fps on the front camera when the HAL front list declares it (skip the HFR-table check for camera 1) | amethyst |

0005-0012 only change `classes.dex`, `classes4.dex` and `classes5.dex`, which
the extractor already rebuilds. All other camera features, modes and the MIVI photo
processing pipeline are unchanged.

## Short film

`VlogProModuleEntry` (mode `0xdb`) is listed when the profile answers
`v5()` true and `e2()` 2. `redmi.CommonNote` turns it on for `Darwin`; the
`Amethyst` profile turns both off. Patch 0009 turns them on. Its module device
asked the HAL for Xiaomi's vlog session `0x800c`, which amethyst's profile never
used and which the Xiaomi 14 HAL refused in houji-miuicamera-port's testing, so
it now uses the standard session (`0`), as houji does. To try the vlog session
on a device, drop the `E3/b.smali` hunk from 0009.

## Gallery

The camera's thumbnail and gallery button only targeted MIUI Gallery. Patch 0010
passes those intents through `AmethystGallery.route()`. With MIUI Gallery
installed nothing changes; without it, the photo opens with `ACTION_VIEW` in the
default gallery (Glimpse, Google Photos, Fossify Gallery, ...) or the system
app picker. If no gallery is installed, the picker says so instead of the camera
crashing.

## Launcher icon

The app ships only a WebP launcher icon, so themed icons (Android 13+,
including Material 3 Expressive launchers) can't tint it.
`MiuiCameraIconOverlay` is a static overlay in `/product/overlay` that replaces
`@mipmap/fl6` with an adaptive icon that has a monochrome layer. The vector
layers come from
[spundone/houji-miuicamera-port](https://github.com/spundone/houji-miuicamera-port)
(MIT). The camera declares nothing overlayable, so the overlay targets SDK 28,
as houji's does.

## Not enabled: these need amethyst's HAL

These features are in the APK, but the `Amethyst` profile turns them off and
each one depends on camera HAL support that couldn't be checked without a
device. Enabling them blindly can produce unprocessed photos or crash the
camera provider (houji-miuicamera-port hit both on the Xiaomi 14).

| Feature | Profile gate | What it needs from the HAL |
| --- | --- | --- |
| Style (Leica Vibrant / Authentic) and Style ORIG | `q4()` (`isSupportCvType`); ORIG also needs style-mask bit 3 | `xiaomi.capabilities.stylizationTypeMask`; the look is rendered by the HAL from `com.xiaomi.sessionparams.stylizationType` |
| Essential Moment (Leica Essential / Legendary, M9 / M3 / M10-R) | `Te/b.W0()` (`isSupportLegendaryMode`) | `com.xiaomi.sessionparams.legendMode`. houji renders it in the app with the community Leica port's code, which targets camera 6.8 and isn't redistributable |
| Fastshot (Street) | `K3()`, `u5()`, `F2()` | `xiaomi.supportedfeatures.streetFeatureMask` |
| Movie (cinematic) | `A2()` | `supportedfeatures.cinematic` |

To check, run this on an amethyst running this build:

```
adb shell dumpsys media.camera | grep -E 'stylizationTypeMask|legendMode|streetFeatureMask|supportedfeatures.cinematic'
```

## Testing still needed on device

* Photo (including MIVI/night), portrait, video, pro and document modes, plus
  post-processing in the background (patch 0002), on LineageOS 24 and
  Evolution X.
* Anything that uses `getANativeWindow` (MiaNode / algo-up paths), now that
  both libraries call `connect()` correctly.
* Camera extensions through `CameraExtensionsProxyXiaomi`.
* Short film: recording a template with several segments, and saving it.
* Thumbnail and gallery button with and without MIUI Gallery installed.
* The themed icon on the launcher (Launcher3 / Pixel Launcher).
