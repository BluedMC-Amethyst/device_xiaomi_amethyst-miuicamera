package com.xiaomi.camera.mivi;

/**
 * Softer sharpening for photos. The app sends the HAL's default sharpness (2 of 0-6) with every
 * request. amethyst's HAL (camera.qcom.milos.so) multiplies its sharpening filter by half of
 * that value: 2 is 1.0x and 1 is 0.5x. It treats 0 as unset and goes back to 1.0x, so 1 is the
 * only softer step. Called from patch 0022 for each request.
 *
 * persist.vendor.camera.amethyst.sharpness sets another value, 1 (soft) to 6; 2 is stock.
 */
public final class AmethystSharpness {
    private static final String PROPERTY = "persist.vendor.camera.amethyst.sharpness";
    private static final int STOCK = 2;
    private static final int SOFT = 1;
    private static final int MAX = 6;
    private static final int AUTHENTIC = 1;

    private static final int LEVEL = configured();

    private AmethystSharpness() {}

    /** The sharpness to send, given the app's own value, the camera mode and the photo style. */
    public static int level(int level, int mode, int style) {
        if (level != STOCK || style == AUTHENTIC) return level;
        switch (mode) {
            case 163: // Photo
            case 171: // Portrait
            case 173: // Night
            case 256: // Leica Essential
                return LEVEL;
            default:
                return level;
        }
    }

    private static int configured() {
        try {
            Object v = Class.forName("android.os.SystemProperties").getMethod("get", String.class)
                    .invoke(null, PROPERTY);
            int n = Integer.parseInt((String) v);
            return n >= SOFT && n <= MAX ? n : SOFT;
        } catch (Throwable t) {
            return SOFT;
        }
    }
}
