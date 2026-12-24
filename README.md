# Xiaomi Camera 6.8 for amethyst

LineageOS 24 / Evolution X integration of Camera **6.8.002090.2** (the Xiaomi
18 Pro CN build, the same one houji-miuicamera-port uses) for amethyst (Redmi
Note 14 Pro+ 5G, SM7635). Native libraries come from amethyst's stock
`system_ext`.

Place this repository at `device/xiaomi/amethyst-miuicamera` and the matching
vendor repository at `vendor/xiaomi/amethyst-miuicamera`. The amethyst device
tree includes both when they are present (`device.mk` inherits `device.mk`,
`BoardConfig.mk` includes `BoardConfig.mk`).

## Device profiles: Global and CN/India

The app loads its device profile by reflection: `com.mi.device.` +
`Build.DEVICE` (first letter capitalised) + a suffix from
`ro.boot.camera.config`, which the bootloader sets per SKU (`0` -> `_pro`,
anything else -> none). amethyst ships in two camera configurations:

| Variant | Profile | Cameras |
| --- | --- | --- |
| Global | `com.mi.device.Amethyst` | 200MP main, no telephoto; zoom stops 0.6 / 1 / 2 / 4 |
| CN / India | `com.mi.device.Amethyst_pro` | 50MP main, 2.5x telephoto (75 mm) |

Camera 6.8 ships **neither profile**. Patch 0001 adds both as plain-named
classes (the loader falls back to `Class.forName` for names missing from its
obfuscated hash table). `Amethyst` extends 6.8's `redmi.CommonNote`;
`Amethyst_pro` extends `Amethyst`. They carry 6.7.000070.0's amethyst values
under 6.8's renamed methods. 112 of 6.7's 124 overrides were matched by call
graph, logged strings and values shared with other profiles. Weak matches were
left at `CommonNote`'s 6.8 defaults instead of guessed (the list is in the
patch header). Test both variants: a wrong lens table shows up as wrong zoom
stops, a missing lens or the wrong sensor size.

## Watermarks: vendor MiSys service

Camera 6.8 writes watermark images, fonts and layouts that the camera HAL
reads through Xiaomi's MiSys common service
(`vendor.xiaomi.hardware.misys.common.IMiSysImpl/default`, AIDL v2), which
HyperOS hosts in `hypsys_vendor`. amethyst's ROMs don't have it, so this tree
adds a small replacement, `vendor.xiaomi.hardware.misys-service.amethyst`
(`misys/service.cpp`):

* It is written directly against libbinder_ndk, using the transaction codes and
  parcel layouts of the AIDL v2 stub the app bundles (interface hash
  `f94424d9…`). No Xiaomi AIDL or libraries are needed.
* It serves only file operations, and only below `/data/vendor/camera` and
  `/mnt/vendor/persist/camera` (realpath-checked, no `..`, the roots themselves
  can't be erased). Writes are atomic (temporary file + rename) and readable by
  the `camera` group. Reads are capped at 512 KiB.
* `MiSysSetProp` is refused, and the virtual camera calls answer "unsupported".
* Failures return a binder error, which the app's proxy raises as
  `RemoteException`. Every call site in the app catches it.

Wiring: `misys/*.rc` (runs as `system`, groups `camera`/`cameraserver`), a VINTF
manifest fragment, an optional framework compatibility matrix entry
(`BoardConfig.mk`), and `sepolicy/vendor/vendor_misys.te`. The service type and
`service_contexts` entry already existed in the amethyst policy. Camera (as
`platform_app`) may call it.

So 6.7's patches that switched watermarks off are gone. Patch 0015 fixes HEIF
saving with frame watermarks.

## JNI and native libraries

* Camera 6.8 declares exactly the same native methods as 6.7 in
  `MiCamAlgoInterfaceJNI` (13) and `MiaNodeJNI` (3). All 23 `com.xiaomi.engine`
  classes the JNI libraries reach by name have identical fields and methods. The
  stock amethyst libraries (below) therefore still fit.
* The APK's own `lib/arm64-v8a` libraries need no system library that 6.7's
  didn't.

### Native library fixups

Both JNI libraries contain `getANativeWindow()`, which calls
`Surface::connect(int, const sp<SurfaceListener>&, bool)` through vtable
slot `0x158`. In LineageOS 23.2 and 24.0 `Surface.h` that slot is
`detachNextBuffer()`. `connect()` is at `0x150`. `extract-files.py`
therefore rewrites `ldr x8, [x8, #0x158]` to `#0x150` (`08 AD 40 F9` ->
`08 A9 40 F9`, exactly one match per library) in **both** libraries.

Also checked against lineage-24.0:

* `connect()` gained two defaulted `bool` parameters
  (`needsAcquiredNotify`, `needsDroppedNotify`). The prebuilt caller leaves
  them unset. That is harmless: the listener's callbacks are no-ops, and
  libgui only forwards those notifications when the listener asks for them.
* All other imported `android::` symbols (`lockImageFromBuffer`,
  `CameraMetadata::getTagFromName/getAndLock/unlock`,
  `VendorTagDescriptorCache`, `AHardwareBuffer_*`) exist with the same
  mangling.
* `libmicampostproc_client` keeps its `remove_needed('libhidltransport.so')`.
  The app reaches campostproc through Java `HwBinder` and does not load this
  library.

## Extraction

Set `AMETHYST_MIUI_CAMERA_APK` to an unmodified 6.8.002090.2 APK, then run
`extract-files.py` against an amethyst stock dump:

```
export AMETHYST_MIUI_CAMERA_APK=/path/to/com.android.camera_6.8.002090.2.apk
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

Accepted SHA-256 (see `camera_apk_source.py`):

| APK | SHA-256 |
| --- | --- |
| `com.android.camera_6.8.002090.2_MemeOSUpdates.com.apk` | `729b0b193d1684e7c14ed0ca56ba15247d58016c70164329de233b49727a2c48` |

The extractor:

1. drops the APK's v1 signature (the platform key re-signs the app at build time),
2. applies `patches-6.8` with apktool,
3. restores every entry except the patched DEX files (`classes`, `classes2`,
   `classes3`, `classes4`, `classes5`, `classes8`, `classes10`) and the manifest
   byte-for-byte from the base APK,
4. compiles `compat/**/*.java` (`AmethystProcessingService`, the MIVI foreground
   service; `AmethystGallery`, the gallery router; `AmethystLeica`, Leica
   Essential; and the houji helpers in `dev.spundone.xcam17.aosp`) into
   `classes11.dex`, registers the service, and adds `<queries>` for
   `VIEW image/*` and `VIEW video/*` to the binary manifest, without rebuilding
   resources,
5. adds Leica Essential's two JNI libraries from the vendor repository's
   `leica/jni` (SHA-256 pinned in `camera_apk_fixup.py`).

`leica/` is not part of the stock dump, so `extract-files.py` keeps it when a full
extraction empties the vendor repository.

The vendor repository stores the result as `MiuiCamera.part_*` (26214400-byte
chunks, marked binary in `.gitattributes`). `vendorsetup.sh` joins them when
`MiuiCamera.apk` is missing or older than any part. The current parts join
to SHA-256 `7629b36247284b18171c63b79fbe0e416b1748612bad06e080d337995dc7f9ab`.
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

## Patches (`patches-6.8`)

Each patch carries its own rationale and the 6.7 -> 6.8 class names in its header.

| Patch | Purpose | Source |
| --- | --- | --- |
| 0001 | `Amethyst` (Global) and `Amethyst_pro` (CN/India) device profiles; drop R8's `final` from `CommonNote` | amethyst (6.7 values) |
| 0002 | Enumerate vendor camera keys when not on HyperOS | flourite 0003 |
| 0003 | Keep pending MIVI captures in a camera foreground service; ignore stale image-reader callbacks | flourite 0004 |
| 0004 | Turn video tracking on by default when the HAL supports it | generic part of flourite 0005 |
| 0005 | Release the temporary brightness boost with `NaN` on AOSP (now three release paths) | flourite 0006 |
| 0006 | Short film (Vlog Pro, mode 219) in the standard session | amethyst, after houji |
| 0007 | Open photos in any gallery when MIUI Gallery is not installed | amethyst, idea from onyx-miuicamera |
| 0008 | Hide the untranslated "权限受限，请联系研发" (permission restricted, contact R&D) developer toast | amethyst |
| 0009 | Tag capture requests with `com.xiaomi.sessionparams.clientName` | houji |
| 0010 | Keep Annex-B start codes in recorded video (AOSP `MPEG4Writer`) | houji |
| 0011 | Short video (MiLive) in the standard session | houji |
| 0012 | Camera haptics with standard Android effects | houji |
| 0013 | Keep 60 fps with the front screen fill light | houji |
| 0014 | Hide video filters whose colour table the firmware doesn't ship | houji, amethyst LUT path |
| 0015 | Fix HEIF saving with frame watermarks | houji |
| 0016 | Save JPEG photos as Ultra HDR (estimated gain map) | houji |
| 0017 | Turn off front camera stabilization at 60 fps (the HAL's EIS buffer count fails stream setup) | amethyst |
| 0018 | Leica Authentic and Leica Vibrant photo styles | amethyst |
| 0019 | Offer the Leica watermarks | amethyst |
| 0020 | Leica filters for photos and videos | amethyst |
| 0021 | Leica Essential (M9, M3, M10R) | amethyst, hook points from houji |
| 0022 | Sharpen photos half as much (Photo, Portrait, Night, Essential; not Authentic) | amethyst |

"houji" is [spundone/houji-miuicamera-port](https://github.com/spundone/houji-miuicamera-port)
(MIT, © 2026 spundone), aosp/patches/6.8.002090.2 at `0d105b94`. Its patches
were applied with its `xcampatch.py` and exported as git patches. The helpers
are in `compat/dev/spundone/xcam17` with houji's `LICENSE`.

6.7's front 1080p60 patch was not carried over: the tester's dumpsys showed
that the front `CustomHFRFpsTable` already lists 1920x1080@60, so it did
nothing, and 6.8's code path is the same.

Front 60 fps did fail, but for a different reason (0017). The front camera
reports `videoStabilization.1080p60fpsSupported`, so the app turned EIS on.
With EIS at 60 fps the HAL asks for more recorder-stream buffers than the
encoder's input surface holds (over 64 slots). cameraserver's
`extendSlotCount(65)` returns `-38`, the session fails with "Unsupported set
of inputs/outputs", and the app closes after its error countdown. 0017 reports
EIS off for front-facing cameras at 60 fps; front 30 fps and the rear cameras
keep stabilization.

## Settings

| Property | Default | Effect |
| --- | --- | --- |
| `persist.vendor.camera.amethyst.ultrahdr` | on | `false` saves plain JPEGs (no gain map) |
| `persist.vendor.camera.amethyst.sharpness` | 1 | photo sharpening, 1 (soft) to 6; `2` is stock |
| `debug.xcam17.heic_ultrahdr` | off | also add a gain map to HEIF photos (experimental) |

## Leica

On Global, the filters work in photos and videos. Known problems: Authentic photos
look too soft, and in Leica Essential autofocus stopped working after zooming in, with
lag. 0018 now makes Authentic change only the colours and 0021 sets up the zoom like
Photo does, but that build hasn't been run on a device yet.

* **Authentic / Vibrant (0018)**: Global's HAL seems to have no second colour
  tuning. There the app renders Authentic with its Xiaomi 13 colour table, in the
  preview and in the photo, and the HAL gets the same settings for both styles.
  Vibrant is the HAL's normal look. On CN/India only the HAL
  renders the styles.
* **Watermarks (0019)** go through the MiSys service like the others. Templates
  keep their own limits (front camera, 200MP, document, panorama).
* **Filters (0020)**: photos use the app's colour tables, videos the firmware's.
  The firmware has no table 133 (Leica Brown), so videos don't offer that one.
* **Leica Essential (0021)** opens the same camera and session as Photo. Stock opens
  the bokeh camera, which Global's HAL can't configure for it. The HAL has no `legendMode`, so
  `compat/AmethystLeica.java` renders the look after capture, when the photo is
  saved. The preview shows the look's colours through a colour table made from the
  same filter, without the vignette and M3's grain and for one fixed brightness, so
  the photo can differ a little. JPEG only, up to 50MP: HEIF photos are
  saved without the look. The Exif thumbnail and any HDR gain map made for the
  unprocessed photo are dropped. If rendering fails, the photo is saved as it is.

Leica Essential's files are in the vendor repository's `leica/`: the parameters and
M3's grain helper go to `/system/etc/miuicamera-leica` (`leica.mk`, and `config.fs`
for the helper's 0755), the filter's JNI libraries into the APK. Without them in
the ROM the mode is hidden. They come from
[android_device_xiaomi_houji-miuicamera-port](https://github.com/spundone/android_device_xiaomi_houji-miuicamera-port)
at `3fe643e6` and are Xiaomi/Leica proprietary, not MIT.

```
adb logcat -s AmethystLeica
```

prints the look, size and render time of each photo, or why it was skipped.

## Short film

`VlogProModuleEntry` (mode `0xdb`) is listed when the profile answers
`m3()` true and `k1()` 2, which the 0001 profile does. Its module device
asked the HAL for Xiaomi's vlog session `0x800c`, which amethyst's profile
never used and which the Xiaomi 14 HAL refused in houji-miuicamera-port's
testing, so 0006 uses the standard session (`0`), as houji does.

## Gallery

The camera's thumbnail and gallery button only targeted MIUI Gallery. Patch 0007
passes those intents through `AmethystGallery.route()`. With MIUI Gallery
installed nothing changes. Without it, the photo opens with `ACTION_VIEW` in the
default gallery (Glimpse, Google Photos, Fossify Gallery, ...) or the system
app picker.

## Launcher icon

The app ships only a WebP launcher icon (`@mipmap/fj5` in 6.8, `fl6` in 6.7),
so themed icons (Android 13+) can't tint it. `MiuiCameraIconOverlay` is a static
overlay in `/product/overlay` that replaces it with an adaptive icon that has a
monochrome layer. The vector layers come from houji-miuicamera-port (MIT).

## Not ported from houji

These depend on houji's lens tables, Xiaomi 14 HAL masks or HyperOS pieces:
Fastshot / Street, lens switching while recording, Dolby Vision, UHD, saliency, consent regions and the style
script. Apart from Leica (0018, 0021) the profile gates are left as 6.7's amethyst
profile had them. To see
what amethyst's HAL offers:

```
adb shell dumpsys media.camera | grep -E 'stylizationTypeMask|legendMode|streetFeatureMask|supportedfeatures.cinematic'
```

### Lens switching while recording on Global

Not possible on the Global HAL. Video switches lenses mid-recording only on the
video SAT camera (role 62). On Global, `camxoverridesettings_global.txt` sets
`filterRoleId=60|62`, but removing it doesn't help. The ultra-wide + wide
logical camera (id 4, physical `[2 0]`) reports
`android.control.zoomRatioRange [1.0, 10.0]`: the ultra-wide is only its
portrait aux camera, not part of its zoom transitions
(`enableSatZoomingButton` is off on Global). Video on that camera clamps 0.6x
to 1x, so 0.6x stops working. Its `com.xiaomi.camera.videosat.zoomRange` of
0.6-10 is only a static default. CN/India's layout (`amethyst.xml`) has the
telephoto in it.

## Testing still needed on device

* **Both variants**: Global (`Amethyst`) and CN/India (`Amethyst_pro`). Check
  lenses, zoom stops, 200MP / 50MP modes and the telephoto.
* The MiSys service: `vendor.misys-amethyst` running, no SELinux denials,
  and watermarks (device, frame, time) on photos and videos. The service and
  policy have only been syntax-checked, not built.
* Photo (including MIVI / night), portrait, video (playback, which needs
  0010), pro, document, short video and short film.
* Ultra HDR photos in Google Photos and the HEIF + frame watermark case.
* Haptics, video filters, front 60 fps (with and without the fill light).
* Camera extensions through `CameraExtensionsProxyXiaomi`.
* The themed icon.
* Leica: Authentic and Vibrant on every lens, at 50MP / 200MP and at night
  (colours); a Leica watermark; each Leica filter in a photo and in a recorded
  file; M9, M3
  (grain) and M10R in Leica Essential, in the preview and the photo, with render times, SELinux denials and
  several quick shots in a row (memory).
