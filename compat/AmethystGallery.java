/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */
package com.xiaomi.camera.mivi;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.util.Log;

/**
 * Hands the camera's gallery intents to any gallery app.
 *
 * <p>MiuiCamera opens the thumbnail and the empty-gallery screen with intents aimed at
 * com.miui.gallery (or com.google.android.apps.photos on some global builds). When that
 * package is installed the intent is returned unchanged, so MIUI Gallery keeps its editor
 * and watermark tools. Otherwise the photo or video is opened with a plain ACTION_VIEW (the
 * gallery screen with CATEGORY_APP_GALLERY), which every gallery handles, and the system's
 * app picker is used when no gallery is the default. The task flags the camera set are kept.
 */
public final class AmethystGallery {
    private static final String TAG = "AmethystGallery";

    private AmethystGallery() {
    }

    public static Intent route(Context context, Intent intent) {
        if (context == null || intent == null || intent.getPackage() == null) {
            return intent;
        }
        try {
            PackageManager pm = context.getPackageManager();
            if (!pm.queryIntentActivities(intent, PackageManager.MATCH_DEFAULT_ONLY).isEmpty()) {
                return intent;
            }
            Intent out;
            Uri data = intent.getData();
            if (data != null) {
                String type = intent.getType();
                if (type == null) {
                    type = context.getContentResolver().getType(data);
                }
                out = new Intent(Intent.ACTION_VIEW);
                out.setDataAndType(data, type);
                if (intent.getExtras() != null) {
                    out.putExtras(intent.getExtras());
                }
                out.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } else {
                out = Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_GALLERY);
            }
            out.addFlags(intent.getFlags());
            if (pm.queryIntentActivities(out, PackageManager.MATCH_DEFAULT_ONLY).isEmpty()) {
                // Nothing visible handles it: let the system picker say so instead of
                // throwing ActivityNotFoundException in callers without a catch.
                Intent chooser = Intent.createChooser(out, null);
                chooser.addFlags(intent.getFlags() & ~Intent.FLAG_GRANT_READ_URI_PERMISSION);
                return chooser;
            }
            Log.d(TAG, "Opening " + out.getAction() + " instead of " + intent.getPackage());
            return out;
        } catch (RuntimeException e) {
            Log.w(TAG, "Keeping the original gallery intent", e);
            return intent;
        }
    }
}
