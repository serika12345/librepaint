/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

package org.krita.android;

import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.PixelCopy;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;

import java.util.HashMap;

/**
 * Reads single pixels of the app's own canvas surface with PixelCopy.
 *
 * The C++ front buffer probe uses it while LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE
 * is on: it requests the colour at points of the drawn trajectory and at points
 * away from it, then compares the colours across reads. Only the canvas
 * SurfaceView is copied; no other window and no full screenshot is read.
 */
public final class CanvasInkProbe {
    private static final Handler HANDLER = new Handler(Looper.getMainLooper());
    private static final HashMap<Long, Long> RESULTS = new HashMap<>();

    private CanvasInkProbe() {
    }

    /**
     * Requests one pixel of the SurfaceView that matches the EGL surface size.
     *
     * @return true when the request was posted, false when no matching view
     *         exists or PixelCopy is unavailable.
     */
    public static boolean request(View root, int width, int height, int x, int y,
                                  long requestId) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            return false;
        }
        SurfaceView view = findSurface(root, width, height);
        if (view == null || x < 0 || y < 0 || x >= width || y >= height) {
            return false;
        }

        try {
            final Bitmap bitmap = Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
            PixelCopy.request(view, new Rect(x, y, x + 1, y + 1), bitmap,
                    result -> {
                        synchronized (RESULTS) {
                            long color = result == PixelCopy.SUCCESS
                                    ? (bitmap.getPixel(0, 0) & 0xffffffffL) : 0L;
                            RESULTS.put(requestId, ((long) result << 32) | color);
                        }
                    }, HANDLER);
            return true;
        } catch (RuntimeException error) {
            return false;
        }
    }

    /**
     * Returns the packed result of one request, or -1 while it is pending.
     * The high 32 bits hold the PixelCopy result, the low 32 bits the ARGB
     * colour.
     */
    public static long poll(long requestId) {
        synchronized (RESULTS) {
            Long packed = RESULTS.remove(requestId);
            return packed == null ? -1L : packed;
        }
    }

    private static SurfaceView findSurface(View view, int width, int height) {
        if (view instanceof SurfaceView) {
            if (view.getWidth() == width && view.getHeight() == height) {
                return (SurfaceView) view;
            }
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); ++index) {
                SurfaceView found = findSurface(group.getChildAt(index), width, height);
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }
}
