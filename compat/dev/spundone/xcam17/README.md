# houji-miuicamera-port helpers

These helpers come from houji-miuicamera-port's AOSP kit
(`aosp/helpers/src/dev/spundone/xcam17/aosp`), MIT licensed (see `LICENSE`).
The `patches-6.8` patches 0009-0016 call them; `camera_apk_fixup.py` compiles them
into the extra DEX with the other `compat/` classes.

Changes for amethyst:

* `Video.java`: video filter tables are looked up in `/vendor/etc/camera/videofilter`
  (where amethyst ships them) as well as `/odm/etc/camera/videofilter`.
* `UltraHdrJpeg.java`: `persist.vendor.camera.amethyst.ultrahdr=false` turns the
  JPEG gain map off.
