package com.xiaomi.camera.mivi;

import android.app.Application;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.ColorSpace;
import android.graphics.Paint;
import android.hardware.camera2.CaptureResult;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;

import com.codex.leicaapp.MadridLegendary;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.Collections;
import java.util.Map;
import java.util.WeakHashMap;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Leica Essential (Legendary mode, module 256): M9, M3 and M10R rendered in the app after
 * capture, because amethyst's HAL has no com.xiaomi.sessionparams.legendMode. The preview gets
 * the look's colours through the app's CV filter renderer. Called from
 * AmethystLeicaHook (patch 0021). The hook points come from houji-miuicamera-port's Leica
 * helper (MIT, (c) 2026 spundone).
 *
 * The looks' stock parameters are passed to the native filter by path from {@link #KIT}, so
 * nothing is copied to the app's data and no app assets are needed.
 */
public final class AmethystLeica {
    private static final String TAG = "AmethystLeica";
    private static final String KIT = "/system/etc/miuicamera-leica";
    private static final String GRAIN = KIT + "/lib/libmonopan_runner.so";
    private static final int MODULE = 256;
    private static final int MAX_PIXELS = 50000000;
    private static final float DEFAULT_LUX = 200f;
    private static final float DEFAULT_CCT = 5500f;
    private static final String TABLE = "amethyst_leica_";
    private static final int TABLE_SIZE = 512;
    private static final int TABLE_CANVAS = 2048;
    private static final float TABLE_LUX = 250f;

    /** Look and last preview result per photo task, from the shutter until it is saved. */
    private static final Map<Object, Object[]> PENDING = Collections.synchronizedMap(new WeakHashMap<>());

    /** The looks' colour tables for the preview. */
    private static final Map<String, int[]> TABLES = new ConcurrentHashMap<>();

    private AmethystLeica() {}

    private static String parameters(String look) {
        switch (look) {
            case "M3":
                return KIT + "/leica_filter_param_m3.bin";
            case "M10R":
                return KIT + "/leica_filter_param_m10r_snapshot.bin";
            default:
                return KIT + "/leica_filter_param_m9_snapshot.bin";
        }
    }

    /** The ROM carries the looks' files; without them the mode stays hidden. */
    public static boolean installed() {
        return new File(parameters("M9")).isFile() && new File(parameters("M3")).isFile()
                && new File(parameters("M10R")).isFile();
    }

    /** The profile's mode list, with Leica Essential when it is installed. */
    public static int[] modes(int[] modes) {
        if (!installed()) return modes;
        int[] out = Arrays.copyOf(modes, modes.length + 1);
        out[modes.length] = MODULE;
        return out;
    }

    /** The preview's colour table for a look, by the name {@link #previewTable} knows. */
    public static String tableName(String look) {
        return TABLE + (look == null ? "M9" : look);
    }

    /**
     * The table for a name from {@link #tableName}, or null for the app's own tables. Called on
     * the preview's GL thread; the caller recycles the bitmap.
     */
    public static Bitmap previewTable(String name) {
        if (name == null || !name.startsWith(TABLE)) return null;
        String look = name.substring(TABLE.length());
        try {
            int[] table = TABLES.get(look);
            if (table == null) {
                table = makeTable(look);
                // Later looks shouldn't have to wait for a photo that is being rendered.
                new Thread(AmethystLeica::makeTables, TAG).start();
            }
            return Bitmap.createBitmap(table, TABLE_SIZE, TABLE_SIZE, Bitmap.Config.ARGB_8888);
        } catch (Throwable t) {
            Log.e(TAG, look + ": no preview table", t);
            return null;
        }
    }

    private static void makeTables() {
        try {
            for (String look : new String[] {"M9", "M3", "M10R"}) makeTable(look);
        } catch (Throwable t) {
            Log.w(TAG, "preview tables", t);
        }
    }

    /**
     * Runs the look on the app's identity table (64 tiles of 64x64: red across, green down, blue
     * by tile). The table sits in the middle of a larger grey canvas, where the look's
     * vignette has almost no effect.
     */
    private static synchronized int[] makeTable(String look) {
        int[] table = TABLES.get(look);
        if (table != null) return table;
        long start = SystemClock.elapsedRealtime();
        table = new int[TABLE_SIZE * TABLE_SIZE];
        for (int y = 0; y < TABLE_SIZE; y++) {
            for (int x = 0; x < TABLE_SIZE; x++) {
                int blue = y / 64 * 8 + x / 64;
                table[y * TABLE_SIZE + x] = 0xFF000000 | level(x % 64) << 16 | level(y % 64) << 8 | level(blue);
            }
        }
        Bitmap canvas = Bitmap.createBitmap(TABLE_CANVAS, TABLE_CANVAS, Bitmap.Config.ARGB_8888);
        try {
            int at = (TABLE_CANVAS - TABLE_SIZE) / 2;
            canvas.eraseColor(0xFF808080);
            canvas.setPixels(table, 0, TABLE_SIZE, at, at, TABLE_SIZE, TABLE_SIZE);
            if (!MadridLegendary.applyFilter(canvas, parameters(look), TABLE_LUX, DEFAULT_CCT, 1f)) {
                throw new IllegalStateException("filter failed");
            }
            if ("M3".equals(look)) grayscale(canvas);
            canvas.getPixels(table, 0, TABLE_SIZE, at, at, TABLE_SIZE, TABLE_SIZE);
        } finally {
            canvas.recycle();
        }
        TABLES.put(look, table);
        Log.i(TAG, look + ": preview table in " + (SystemClock.elapsedRealtime() - start) + " ms");
        return table;
    }

    private static int level(int step) {
        return (step * 255 + 31) / 63;
    }

    /** At the shutter: note the look, which may change before the photo is saved. */
    public static void remember(Object task, String look, CaptureResult preview) {
        if (task != null) PENDING.put(task, new Object[] {look == null ? "M9" : look, preview});
    }

    /** Before saving: the rendered JPEG, or null to keep the photo as it is. */
    public static byte[] render(Object task, byte[] jpeg, CaptureResult result) {
        Object[] shot = PENDING.remove(task);
        if (shot == null) return null;
        String look = (String) shot[0];
        if (jpeg == null || jpeg.length < 4 || (jpeg[0] & 0xFF) != 0xFF || (jpeg[1] & 0xFF) != 0xD8) {
            Log.w(TAG, look + ": not a JPEG (Settings > Photo format), saved without the look");
            return null;
        }
        if (Looper.myLooper() == Looper.getMainLooper()) {
            Log.w(TAG, look + ": saving on the main thread, saved without the look");
            return null;
        }
        try {
            return render(look, jpeg, result, (CaptureResult) shot[1]);
        } catch (Throwable t) {
            // Includes OutOfMemoryError and UnsatisfiedLinkError: never lose the photo.
            Log.e(TAG, look + ": failed, saved without the look", t);
            return null;
        }
    }

    private static synchronized byte[] render(String look, byte[] jpeg, CaptureResult result, CaptureResult preview) {
        long start = SystemClock.elapsedRealtime();
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, options);
        if (options.outWidth <= 0 || options.outHeight <= 0
                || (long) options.outWidth * options.outHeight > MAX_PIXELS) {
            Log.w(TAG, look + ": unsupported size " + options.outWidth + "x" + options.outHeight);
            return null;
        }
        options.inJustDecodeBounds = false;
        options.inMutable = true;
        options.inPreferredConfig = Bitmap.Config.ARGB_8888;
        options.inPreferredColorSpace = ColorSpace.get(ColorSpace.Named.SRGB);
        Bitmap bitmap = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, options);
        if (bitmap == null) return null;
        try {
            // A gain map made for the unprocessed photo doesn't fit the look.
            bitmap.setGainmap(null);
            float lux = clamp(metadata(result, preview, false), DEFAULT_LUX, 0f, 1000f);
            float cct = clamp(metadata(result, preview, true), DEFAULT_CCT, 1500f, 15000f);
            float zoom = clamp(zoom(result, preview), 1f, 0.1f, 200f);
            if (!MadridLegendary.applyFilter(bitmap, parameters(look), lux, cct, zoom)) {
                Log.e(TAG, look + ": filter failed, saved without the look");
                return null;
            }
            if ("M3".equals(look) && !grain(bitmap)) {
                Log.w(TAG, "M3: grain unavailable, plain black and white");
                grayscale(bitmap);
            }
            ByteArrayOutputStream out = new ByteArrayOutputStream(jpeg.length);
            if (!bitmap.compress(Bitmap.CompressFormat.JPEG, 95, out)) return null;
            byte[] rendered = copyExif(jpeg, out.toByteArray());
            Log.i(TAG, look + ": rendered " + bitmap.getWidth() + "x" + bitmap.getHeight() + " lux=" + lux
                    + " cct=" + cct + " zoom=" + zoom + " in " + (SystemClock.elapsedRealtime() - start) + " ms");
            return rendered;
        } finally {
            bitmap.recycle();
        }
    }

    private static boolean grain(Bitmap bitmap) {
        try {
            Application app = (Application) Class.forName("android.app.ActivityThread")
                    .getMethod("currentApplication").invoke(null);
            return MadridLegendary.applyGrain(bitmap, GRAIN, app.getCacheDir().getAbsolutePath());
        } catch (ReflectiveOperationException e) {
            Log.w(TAG, "M3: no application", e);
            return false;
        }
    }

    private static void grayscale(Bitmap bitmap) {
        ColorMatrix matrix = new ColorMatrix();
        matrix.setSaturation(0f);
        Paint paint = new Paint();
        paint.setColorFilter(new ColorMatrixColorFilter(matrix));
        new Canvas(bitmap).drawBitmap(bitmap, 0f, 0f, paint);
    }

    private static float clamp(float value, float fallback, float min, float max) {
        return Float.isNaN(value) || Float.isInfinite(value) ? fallback : Math.max(min, Math.min(max, value));
    }

    private static float zoom(CaptureResult result, CaptureResult preview) {
        Float zoom = result == null ? null : result.get(CaptureResult.CONTROL_ZOOM_RATIO);
        if (zoom == null && preview != null) zoom = preview.get(CaptureResult.CONTROL_ZOOM_RATIO);
        return zoom == null ? Float.NaN : zoom;
    }

    private static float metadata(CaptureResult result, CaptureResult preview, boolean cct) {
        float value = metadata(result, cct);
        return Float.isNaN(value) ? metadata(preview, cct) : value;
    }

    /** The scene's lux index or colour temperature, from the vendor keys the HAL reports. */
    private static float metadata(CaptureResult result, boolean cct) {
        if (result == null) return Float.NaN;
        try {
            for (CaptureResult.Key<?> key : result.getKeys()) {
                boolean wanted;
                switch (key.getName()) {
                    case "org.quic.camera2.statsconfigs.AWBFrameControlCCT":
                    case "org.quic.camera2.statsconfigs.AWBFrameControl":
                    case "com.qti.stats.internal.perFrame.frameControl.AWBFrameControl":
                    case "xiaomi.camera.awb.colorTemperature":
                        wanted = cct;
                        break;
                    case "com.xiaomi.mivi2.luxIndex":
                    case "org.quic.camera2.statsconfigs.AECLuxIndex":
                        wanted = !cct;
                        break;
                    default:
                        wanted = false;
                }
                float value = wanted ? number(result.get(key), cct) : Float.NaN;
                if (!Float.isNaN(value) && !Float.isInfinite(value) && value > 0f) return value;
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "metadata unreadable", e);
        }
        return Float.NaN;
    }

    private static float number(Object value, boolean cct) {
        if (value instanceof Number) return ((Number) value).floatValue();
        if (value instanceof float[] && ((float[]) value).length > 0) return ((float[]) value)[0];
        if (value instanceof int[] && ((int[]) value).length > 0) return ((int[]) value)[0];
        // AWBFrameControl: the colour temperature follows the three gains.
        if (cct && value instanceof byte[] && ((byte[]) value).length >= 16) {
            return ByteBuffer.wrap((byte[]) value).order(ByteOrder.nativeOrder()).getInt(12);
        }
        return Float.NaN;
    }

    /** The rendered JPEG with the source's Exif segment, less its thumbnail of the old look. */
    static byte[] copyExif(byte[] source, byte[] rendered) {
        int at = 2;
        while (at + 4 <= source.length && (source[at] & 0xFF) == 0xFF) {
            int marker = source[at + 1] & 0xFF;
            int length = ((source[at + 2] & 0xFF) << 8) | (source[at + 3] & 0xFF);
            if (marker == 0xDA || marker == 0xD9 || length < 2 || at + 2 + length > source.length) break;
            if (marker == 0xE1 && length >= 16 && source[at + 4] == 'E' && source[at + 5] == 'x'
                    && source[at + 6] == 'i' && source[at + 7] == 'f' && source[at + 8] == 0) {
                byte[] exif = Arrays.copyOfRange(source, at, at + 2 + length);
                dropThumbnail(exif);
                byte[] out = new byte[rendered.length + exif.length];
                System.arraycopy(rendered, 0, out, 0, 2);
                System.arraycopy(exif, 0, out, 2, exif.length);
                System.arraycopy(rendered, 2, out, 2 + exif.length, rendered.length - 2);
                return out;
            }
            at += 2 + length;
        }
        return rendered;
    }

    /** Unlinks IFD1. The TIFF header starts after the marker, the length and "Exif\0\0". */
    private static void dropThumbnail(byte[] exif) {
        int tiff = 10;
        ByteBuffer b = ByteBuffer.wrap(exif);
        b.order(exif[tiff] == 'I' ? ByteOrder.LITTLE_ENDIAN : ByteOrder.BIG_ENDIAN);
        long ifd0 = b.getInt(tiff + 4) & 0xFFFFFFFFL;
        if (tiff + ifd0 + 2 > exif.length) return;
        long next = tiff + ifd0 + 2 + 12L * (b.getShort((int) (tiff + ifd0)) & 0xFFFF);
        if (next + 4 <= exif.length) b.putInt((int) next, 0);
    }
}
