package com.xreal.pikachuxr;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.opengl.GLES30;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.provider.MediaStore;
import android.util.Log;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * 1-Click Auto-Save-to-Gallery Screenshot Engine for Pikachu Spatial Partner XR.
 *
 * - Dual-Display MR Mode (Glasses + Phone Controller): captures the live 1920x1080 OpenGL ES 3.0
 *   3D frame directly from the glasses render thread AND composites the phone controller UI beside
 *   it so reviewers can annotate either the 3D scene or any phone button in one photo!
 * - Single-Screen Phone / Mirror Mode: captures the live OpenGL ES 3.0 3D scene + HUD buttons
 *   (never producing a black GLSurfaceView hole) and saves straight to the system Photo Album
 *   (Pictures/PikachuXR) via Scoped Storage MediaStore with zero permission popups on Android 10-16.
 */
public final class PikaScreenshotHelper {
    private static final String TAG = "PikachuXR";
    private static final String ALBUM_SUBDIR = "PikachuXR";

    private static final int MODE_IDLE         = 0;
    private static final int MODE_WAIT_GLASSES = 1;
    private static final int MODE_WAIT_MONO    = 2;

    private static final Object sLock = new Object();
    private static volatile int sPendingMode = MODE_IDLE;
    private static int sRequestSeq = 0;
    private static Bitmap sPendingUiBmp = null;
    private static Context sPendingAppCtx = null;

    private static final Handler sMainHandler = new Handler(Looper.getMainLooper());
    private static HandlerThread sWorkerThread;
    private static Handler sWorkerHandler;

    private PikaScreenshotHelper() {}

    private static synchronized Handler getWorkerHandler() {
        if (sWorkerThread == null || !sWorkerThread.isAlive()) {
            sWorkerThread = new HandlerThread("PikaScreenshotWorker");
            sWorkerThread.start();
            sWorkerHandler = new Handler(sWorkerThread.getLooper());
        }
        return sWorkerHandler;
    }

    /**
     * Triggered from PikaMrControlActivity (Phone Companion Controller in Dual-Display MR Mode).
     */
    public static void captureFromController(final Activity activity, final View rootView) {
        if (activity == null || activity.isFinishing() || rootView == null) return;
        final Context appCtx = activity.getApplicationContext();

        // 1. Capture phone UI BEFORE playing shutter flash
        final Bitmap phoneBmp = captureViewToBitmapSafe(rootView, true);
        playShutterFlash(activity);
        PikaNative.dispatchFeedback(appCtx, (7 << 8) | 6);

        boolean glassesActive = PikaGlassActivity.isShowingOnGlasses()
                || PikaGlassPresentation.isShowingOnGlasses();
        if (!glassesActive) {
            if (phoneBmp != null) {
                getWorkerHandler().post(() -> saveBitmapToSystemGallery(appCtx, phoneBmp, "操控面板"));
            } else {
                postToast(appCtx, "⚠️ 截图失败：画面尚未就绪");
            }
            return;
        }

        final int seq;
        synchronized (sLock) {
            if (sPendingUiBmp != null && sPendingUiBmp != phoneBmp) {
                sPendingUiBmp.recycle();
            }
            sPendingUiBmp = phoneBmp;
            sPendingAppCtx = appCtx;
            sPendingMode = MODE_WAIT_GLASSES;
            seq = ++sRequestSeq;
        }

        // 380ms safety fallback if glasses display is momentarily asleep/paused
        sMainHandler.postDelayed(() -> {
            final Bitmap fallbackBmp;
            final Context ctx;
            synchronized (sLock) {
                if (sPendingMode != MODE_WAIT_GLASSES || seq != sRequestSeq) {
                    return;
                }
                sPendingMode = MODE_IDLE;
                fallbackBmp = sPendingUiBmp;
                sPendingUiBmp = null;
                ctx = sPendingAppCtx;
            }
            if (fallbackBmp != null && ctx != null) {
                getWorkerHandler().post(() -> saveBitmapToSystemGallery(ctx, fallbackBmp, "操控面板"));
            }
        }, 380L);
    }

    /**
     * Triggered from MainActivity (Single-Screen Phone 3D / Mirror AR Mode).
     */
    public static void captureFromMain(final Activity activity, final ViewGroup rootLayout) {
        if (activity == null || activity.isFinishing() || rootLayout == null) return;
        final Context appCtx = activity.getApplicationContext();

        // 1. Capture transparent UI overlay (skipping GLSurfaceView) BEFORE playing shutter flash
        final Bitmap overlayBmp = captureOverlayExcludingSurfaceView(rootLayout);
        playShutterFlash(activity);
        PikaNative.dispatchFeedback(appCtx, (7 << 8) | 6);

        final int seq;
        synchronized (sLock) {
            if (sPendingUiBmp != null && sPendingUiBmp != overlayBmp) {
                sPendingUiBmp.recycle();
            }
            sPendingUiBmp = overlayBmp;
            sPendingAppCtx = appCtx;
            sPendingMode = MODE_WAIT_MONO;
            seq = ++sRequestSeq;
        }

        sMainHandler.postDelayed(() -> {
            final Bitmap fallbackBmp;
            final Context ctx;
            synchronized (sLock) {
                if (sPendingMode != MODE_WAIT_MONO || seq != sRequestSeq) {
                    return;
                }
                sPendingMode = MODE_IDLE;
                fallbackBmp = sPendingUiBmp;
                sPendingUiBmp = null;
                ctx = sPendingAppCtx;
            }
            if (fallbackBmp != null && ctx != null) {
                getWorkerHandler().post(() -> saveBitmapToSystemGallery(ctx, fallbackBmp, "手机画面"));
            }
        }, 380L);
    }

    /**
     * Called at the end of PikaGlassActivity / PikaGlassPresentation onDrawFrame (GL Thread).
     * Zero-cost (<2ns) when no screenshot is requested.
     */
    public static void onGlassesGlFrameRendered(Context ctx, int surfaceW, int surfaceH) {
        if (sPendingMode != MODE_WAIT_GLASSES) return;
        if (surfaceW <= 0 || surfaceH <= 0) return;

        final Bitmap phoneBmp;
        final Context appCtx;
        synchronized (sLock) {
            if (sPendingMode != MODE_WAIT_GLASSES) return;
            sPendingMode = MODE_IDLE;
            phoneBmp = sPendingUiBmp;
            sPendingUiBmp = null;
            appCtx = (sPendingAppCtx != null) ? sPendingAppCtx
                    : (ctx != null ? ctx.getApplicationContext() : null);
        }
        if (appCtx == null) return;

        int rmode = PikaNative.getDisplayRenderMode(appCtx);
        boolean isSbs = (rmode == PikaNative.DISPLAY_MODE_HALF_3D)
                || (rmode == PikaNative.DISPLAY_MODE_FULL_3D && surfaceW >= 3000);
        final int capW = isSbs ? Math.max(1, surfaceW / 2) : surfaceW;
        final int capH = surfaceH;
        final boolean unstretchHalfSbs = (rmode == PikaNative.DISPLAY_MODE_HALF_3D && capW < capH);

        final ByteBuffer rgbaBuf = readGlFramebufferRgba(capW, capH);
        if (rgbaBuf == null) {
            if (phoneBmp != null) {
                getWorkerHandler().post(() -> saveBitmapToSystemGallery(appCtx, phoneBmp, "操控面板"));
            }
            return;
        }

        getWorkerHandler().post(() -> {
            Bitmap eyeBmp = convertGlRgbaToBitmap(rgbaBuf, capW, capH);
            if (eyeBmp != null && unstretchHalfSbs) {
                int targetW = Math.round(capH * (16.0f / 9.0f));
                Bitmap scaled = Bitmap.createScaledBitmap(eyeBmp, targetW, capH, true);
                if (scaled != eyeBmp) {
                    eyeBmp.recycle();
                    eyeBmp = scaled;
                }
            }
            Bitmap finalBmp = compositeGlassesAndPhone(eyeBmp, phoneBmp);
            if (finalBmp != null) {
                saveBitmapToSystemGallery(appCtx, finalBmp, "眼镜3D+操控台");
            }
        });
    }

    /**
     * Called at the end of MainActivity onDrawFrame (GL Thread).
     * Zero-cost (<2ns) when no screenshot is requested.
     */
    public static void onMonoGlFrameRendered(Context ctx, int surfaceW, int surfaceH) {
        if (sPendingMode != MODE_WAIT_MONO) return;
        if (surfaceW <= 0 || surfaceH <= 0) return;

        final Bitmap overlayBmp;
        final Context appCtx;
        synchronized (sLock) {
            if (sPendingMode != MODE_WAIT_MONO) return;
            sPendingMode = MODE_IDLE;
            overlayBmp = sPendingUiBmp;
            sPendingUiBmp = null;
            appCtx = (sPendingAppCtx != null) ? sPendingAppCtx
                    : (ctx != null ? ctx.getApplicationContext() : null);
        }
        if (appCtx == null) return;

        final int capW = surfaceW;
        final int capH = surfaceH;
        final ByteBuffer rgbaBuf = readGlFramebufferRgba(capW, capH);
        if (rgbaBuf == null) {
            if (overlayBmp != null) {
                getWorkerHandler().post(() -> saveBitmapToSystemGallery(appCtx, overlayBmp, "手机画面"));
            }
            return;
        }

        getWorkerHandler().post(() -> {
            Bitmap glBmp = convertGlRgbaToBitmap(rgbaBuf, capW, capH);
            if (glBmp != null && overlayBmp != null) {
                Canvas c = new Canvas(glBmp);
                Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
                Rect dst = new Rect(0, 0, glBmp.getWidth(), glBmp.getHeight());
                c.drawBitmap(overlayBmp, null, dst, p);
                overlayBmp.recycle();
            }
            if (glBmp != null) {
                saveBitmapToSystemGallery(appCtx, glBmp, "3D实机画面");
            }
        });
    }

    private static ByteBuffer readGlFramebufferRgba(int w, int h) {
        try {
            ByteBuffer buf = ByteBuffer.allocateDirect(w * h * 4).order(ByteOrder.LITTLE_ENDIAN);
            GLES30.glBindFramebuffer(GLES30.GL_READ_FRAMEBUFFER, 0);
            GLES30.glPixelStorei(GLES30.GL_PACK_ALIGNMENT, 4);
            GLES30.glReadPixels(0, 0, w, h, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, buf);
            buf.rewind();
            return buf;
        } catch (Throwable t) {
            Log.w(TAG, "readGlFramebufferRgba failed: " + t.getMessage());
            return null;
        }
    }

    private static Bitmap convertGlRgbaToBitmap(ByteBuffer rgbaBuf, int w, int h) {
        try {
            rgbaBuf.rewind();
            IntBuffer ib = rgbaBuf.order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
            int[] pixels = new int[w * h];
            for (int y = 0; y < h; y++) {
                int srcRowOff = y * w;
                int dstRowOff = (h - 1 - y) * w; // Flip OpenGL bottom-left origin to top-left
                for (int x = 0; x < w; x++) {
                    int v = ib.get(srcRowOff + x);
                    // LE GL_RGBA (0xAABBGGRR) -> Android Color int (0xFFRRGGBB, opaque alpha!)
                    pixels[dstRowOff + x] = 0xFF000000
                            | ((v & 0xFF) << 16)
                            | (v & 0xFF00)
                            | ((v >>> 16) & 0xFF);
                }
            }
            Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            bmp.setPixels(pixels, 0, w, 0, 0, w, h);
            return bmp;
        } catch (Throwable t) {
            Log.w(TAG, "convertGlRgbaToBitmap error: " + t.getMessage());
            return null;
        }
    }

    private static Bitmap compositeGlassesAndPhone(Bitmap eyeBmp, Bitmap phoneBmp) {
        if (eyeBmp == null) return phoneBmp;
        if (phoneBmp == null) return eyeBmp;
        try {
            int h = eyeBmp.getHeight();
            int eyeW = eyeBmp.getWidth();
            int dividerW = 4;
            int phoneScaledW = Math.max(240,
                    Math.round((float) phoneBmp.getWidth() * ((float) h / Math.max(1, phoneBmp.getHeight()))));

            Bitmap out = Bitmap.createBitmap(eyeW + dividerW + phoneScaledW, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(out);
            c.drawColor(Color.BLACK);

            Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
            c.drawBitmap(eyeBmp, 0f, 0f, null);

            Paint divPaint = new Paint();
            divPaint.setColor(Color.parseColor("#FFE047"));
            c.drawRect(eyeW, 0, eyeW + dividerW, h, divPaint);

            Rect dstPhone = new Rect(eyeW + dividerW, 0, eyeW + dividerW + phoneScaledW, h);
            c.drawBitmap(phoneBmp, null, dstPhone, paint);

            eyeBmp.recycle();
            phoneBmp.recycle();
            return out;
        } catch (Throwable t) {
            Log.w(TAG, "compositeGlassesAndPhone fallback: " + t.getMessage());
            if (phoneBmp != null) phoneBmp.recycle();
            return eyeBmp;
        }
    }

    private static Bitmap captureViewToBitmapSafe(View v, boolean opaqueBg) {
        try {
            int w = v.getWidth();
            int h = v.getHeight();
            if (w <= 0 || h <= 0) return null;
            Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(bmp);
            if (opaqueBg) {
                c.drawColor(Color.parseColor("#110D1A"));
            }
            v.draw(c);
            return bmp;
        } catch (Throwable t) {
            Log.w(TAG, "captureViewToBitmapSafe notice: " + t.getMessage());
            return null;
        }
    }

    private static Bitmap captureOverlayExcludingSurfaceView(ViewGroup root) {
        try {
            int w = root.getWidth();
            int h = root.getHeight();
            if (w <= 0 || h <= 0) return null;
            Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(bmp);
            for (int i = 0; i < root.getChildCount(); i++) {
                View child = root.getChildAt(i);
                if (child == null || child.getVisibility() != View.VISIBLE) continue;
                if (child instanceof SurfaceView) continue;
                int save = c.save();
                c.translate(child.getLeft(), child.getTop());
                child.draw(c);
                c.restoreToCount(save);
            }
            return bmp;
        } catch (Throwable t) {
            Log.w(TAG, "captureOverlayExcludingSurfaceView notice: " + t.getMessage());
            return null;
        }
    }

    private static void playShutterFlash(Activity activity) {
        try {
            View decor = activity.getWindow() != null ? activity.getWindow().getDecorView() : null;
            if (!(decor instanceof ViewGroup)) return;
            final ViewGroup vg = (ViewGroup) decor;
            final View flash = new View(activity);
            flash.setBackgroundColor(Color.argb(175, 255, 255, 255));
            flash.setClickable(false);
            flash.setFocusable(false);
            vg.addView(flash, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            flash.animate()
                    .alpha(0f)
                    .setDuration(180L)
                    .withEndAction(() -> {
                        try { vg.removeView(flash); } catch (Throwable ignored) {}
                    })
                    .start();
        } catch (Throwable ignored) {
        }
    }

    @SuppressWarnings("deprecation")
    private static void saveBitmapToSystemGallery(Context ctx, Bitmap bmp, String modeLabel) {
        if (ctx == null || bmp == null) return;
        String ts = new SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.US).format(new Date());
        String fileName = "PikachuXR_" + ts + ".png";
        boolean savedOk = false;
        String shownPath = "Pictures/" + ALBUM_SUBDIR + "/" + fileName;

        try {
            if (Build.VERSION.SDK_INT >= 29) {
                ContentResolver resolver = ctx.getContentResolver();
                ContentValues values = new ContentValues();
                values.put(MediaStore.Images.Media.DISPLAY_NAME, fileName);
                values.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
                values.put(MediaStore.Images.Media.RELATIVE_PATH,
                        Environment.DIRECTORY_PICTURES + "/" + ALBUM_SUBDIR);
                values.put(MediaStore.Images.Media.DATE_ADDED, System.currentTimeMillis() / 1000L);
                values.put(MediaStore.Images.Media.DATE_TAKEN, System.currentTimeMillis());
                values.put(MediaStore.Images.Media.IS_PENDING, 1);

                Uri uri = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values);
                if (uri != null) {
                    try (OutputStream os = resolver.openOutputStream(uri)) {
                        if (os != null && bmp.compress(Bitmap.CompressFormat.PNG, 100, os)) {
                            os.flush();
                            savedOk = true;
                        }
                    }
                    if (savedOk) {
                        ContentValues publish = new ContentValues();
                        publish.put(MediaStore.Images.Media.IS_PENDING, 0);
                        resolver.update(uri, publish, null, null);
                    } else {
                        resolver.delete(uri, null, null);
                    }
                }
            } else {
                File pubDir = new File(
                        Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES),
                        ALBUM_SUBDIR);
                if (!pubDir.exists()) {
                    pubDir.mkdirs();
                }
                File outFile = new File(pubDir, fileName);
                try (FileOutputStream fos = new FileOutputStream(outFile)) {
                    if (bmp.compress(Bitmap.CompressFormat.PNG, 100, fos)) {
                        fos.flush();
                        savedOk = true;
                        shownPath = outFile.getAbsolutePath();
                    }
                }
                if (savedOk) {
                    MediaScannerConnection.scanFile(ctx,
                            new String[]{outFile.getAbsolutePath()},
                            new String[]{"image/png"}, null);
                    try {
                        ctx.sendBroadcast(new Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(outFile)));
                    } catch (Throwable ignored) {
                    }
                }
            }

            // Fallback to external app-private Pictures if a custom ROM blocked public MediaStore
            if (!savedOk) {
                File privDir = ctx.getExternalFilesDir(Environment.DIRECTORY_PICTURES);
                if (privDir != null) {
                    if (!privDir.exists()) privDir.mkdirs();
                    File privFile = new File(privDir, fileName);
                    try (FileOutputStream fos = new FileOutputStream(privFile)) {
                        if (bmp.compress(Bitmap.CompressFormat.PNG, 100, fos)) {
                            fos.flush();
                            savedOk = true;
                            shownPath = privFile.getAbsolutePath();
                            MediaScannerConnection.scanFile(ctx,
                                    new String[]{privFile.getAbsolutePath()},
                                    new String[]{"image/png"}, null);
                        }
                    }
                }
            }
        } catch (Throwable t) {
            Log.e(TAG, "saveBitmapToSystemGallery error", t);
            PikaDiagnostics.recordBreadcrumb("Screenshot save error: " + t.getMessage());
        } finally {
            try { bmp.recycle(); } catch (Throwable ignored) {}
        }

        int lang = PikaI18n.getLang(ctx);
        if (savedOk) {
            PikaDiagnostics.recordBreadcrumb("Saved screenshot (" + modeLabel + "): " + shownPath);
            postToast(ctx, PikaI18n.screenshotSavedToast(lang, modeLabel, shownPath));
        } else {
            postToast(ctx, PikaI18n.screenshotFailedToast(lang));
        }
    }

    private static void postToast(final Context ctx, final String msg) {
        if (ctx == null) return;
        sMainHandler.post(() -> {
            try {
                Toast.makeText(ctx, msg, Toast.LENGTH_SHORT).show();
            } catch (Throwable ignored) {
            }
        });
    }
}
