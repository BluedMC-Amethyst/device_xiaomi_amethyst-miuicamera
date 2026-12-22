package com.codex.leicaapp;

import android.graphics.Bitmap;

/**
 * JNI binding of libmadridlegend.so (from the community Leica port of Camera 6.8). The
 * library looks its methods up by this exact class name; nothing else of the port's Java
 * code is used. See com.xiaomi.camera.mivi.AmethystLeica.
 */
public final class MadridLegendary {
    static {
        System.loadLibrary("madridlegend");
    }

    private MadridLegendary() {}

    /** Applies a look's stock LUT and shading parameters in place. */
    static native boolean filter(Bitmap bitmap, String parameters, float lux, float cct, float zoom, float seed);

    /** Applies M3's film grain in place, in a helper process. */
    static native boolean grain(Bitmap bitmap, String runner, String cacheDir);

    public static boolean applyFilter(Bitmap bitmap, String parameters, float lux, float cct, float zoom) {
        return filter(bitmap, parameters, lux, cct, zoom, 0f);
    }

    public static boolean applyGrain(Bitmap bitmap, String runner, String cacheDir) {
        return grain(bitmap, runner, cacheDir);
    }
}
