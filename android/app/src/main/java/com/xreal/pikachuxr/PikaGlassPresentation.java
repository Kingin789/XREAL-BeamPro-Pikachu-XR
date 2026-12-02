package com.xreal.pikachuxr;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.Color;
import android.opengl.GLSurfaceView;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

import java.lang.ref.WeakReference;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * Multi-Device & Multi-Glasses Secondary Display Renderer (TYPE_PRESENTATION).
 *
 * - Primary path on Genuine XREAL Beam Pro ("eva" / X4000): attaches directly onto physical glasses
 *   display while keeping NRShadowActivity alive underneath (zero Sys2038 / zero 6DoF IPC disruption).
 * - Automatic BAL fallback on ported NebulaOS phones (e.g. OnePlus 13) and zero-permission direct DP
 *   path on phones without Nebula.
 * - XREAL One / One Pro / 1S safe: strictly verifies Display.getSupportedModes() before requesting 72Hz,
 *   preserving native 60Hz / 90Hz / 120Hz when 72Hz is absent to prevent DP handshake black screens.
 */
public final class PikaGlassPresentation extends Presentation implements GLSurfaceView.Renderer {
    private static final String TAG = "PikachuXR";
    private static final Object sLock = new Object();
    private static volatile PikaGlassPresentation sActive;

    private final WeakReference<Activity> mHostRef;
    private GLSurfaceView mGlView;
    private String mServiceParams = "";
    private int mSurfaceW = 3840;
    private int mSurfaceH = 1080;
    private volatile boolean mStarted = false;

    public PikaGlassPresentation(Activity hostActivity, Display targetDisplay, String serviceParams) {
        super(hostActivity, targetDisplay, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        mHostRef = new WeakReference<>(hostActivity);
        mServiceParams = (serviceParams != null) ? serviceParams : "";
    }

    public static boolean showOrUpdate(Activity host, Display target, String serviceParams, boolean forceRecreate) {
        if (host == null || host.isFinishing() || host.isDestroyed()) return false;
        if (target == null || !target.isValid() || PikaEntryActivity.isVirtualOrNonPhysicalDisplay(target)) {
            return false;
        }
        synchronized (sLock) {
            PikaGlassPresentation cur = sActive;
            if (cur != null) {
                boolean sameHost = (cur.mHostRef.get() == host);
                boolean sameDisp = (cur.getDisplay() != null
                        && cur.getDisplay().isValid()
                        && cur.getDisplay().getDisplayId() == target.getDisplayId());
                if (!forceRecreate && cur.isShowing() && sameHost && sameDisp) {
                    if (serviceParams != null && !serviceParams.isEmpty() && !serviceParams.equals(cur.mServiceParams)) {
                        cur.mServiceParams = serviceParams;
                        PikaNative.setServiceParamsCached(serviceParams);
                        if (PikaNative.isLoaded()) {
                            PikaNative.nativeInitSession(host, serviceParams);
                        }
                    }
                    cur.applyCurrentRenderModeOnUiThread();
                    return true;
                }
                cur.safeDismissInternal();
                sActive = null;
            }

            try {
                PikaNative.prewarmAudioAsync(host);
                if (PikaNative.isLoaded()) {
                    PikaNative.nativeSetExternalGlassesConnected(true);
                    PikaNative.nativeSetDisplayRenderMode(PikaNative.getDisplayRenderMode(host));
                }
                PikaGlassPresentation next = new PikaGlassPresentation(host, target, serviceParams);
                next.show();
                sActive = next;
                PikaDiagnostics.recordBreadcrumb("Presentation shown on displayId=" + target.getDisplayId()
                        + " mode=" + PikaNative.getDisplayRenderMode(host)
                        + " has72Hz=" + displaySupports72Hz(target));
                Log.i(TAG, "[Presentation] Attached stereo/spatial view on displayId=" + target.getDisplayId());
                return true;
            } catch (Throwable t) {
                Log.e(TAG, "[Presentation] showOrUpdate failed on displayId=" + target.getDisplayId(), t);
                PikaDiagnostics.recordBreadcrumb("Presentation show error: " + t.getMessage());
                return false;
            }
        }
    }

    public static boolean isShowingOnGlasses() {
        final PikaGlassPresentation cur = sActive;
        return cur != null && cur.isShowing() && cur.mStarted
                && cur.getDisplay() != null && cur.getDisplay().isValid();
    }

    public static int getActiveDisplayId() {
        final PikaGlassPresentation cur = sActive;
        if (cur != null && cur.isShowing() && cur.getDisplay() != null) {
            return cur.getDisplay().getDisplayId();
        }
        return -1;
    }

    public static Activity getActiveHostActivity() {
        final PikaGlassPresentation cur = sActive;
        return (cur != null) ? cur.mHostRef.get() : null;
    }

    public static void retryInitIfActive() {
        final PikaGlassPresentation cur = sActive;
        if (cur != null && cur.isShowing() && PikaNative.isLoaded()) {
            Activity host = cur.mHostRef.get();
            Context ctx = (host != null) ? host : cur.getContext();
            try {
                PikaNative.nativeInitSession(ctx, cur.mServiceParams);
            } catch (Throwable t) {
                Log.w(TAG, "[Presentation] retryInitIfActive notice: " + t.getMessage());
            }
        }
    }

    public static void syncActiveRenderMode() {
        final PikaGlassPresentation cur = sActive;
        if (cur != null && cur.isShowing()) {
            Activity host = cur.mHostRef.get();
            if (host != null) {
                host.runOnUiThread(cur::applyCurrentRenderModeOnUiThread);
            } else {
                cur.applyCurrentRenderModeOnUiThread();
            }
        }
    }

    public static void notifyDisplayChanged(int displayId) {
        final PikaGlassPresentation cur = sActive;
        if (cur != null && cur.isShowing() && cur.getDisplay() != null
                && cur.getDisplay().getDisplayId() == displayId) {
            Activity host = cur.mHostRef.get();
            if (host != null) {
                host.runOnUiThread(cur::applyCurrentRenderModeOnUiThread);
            }
        }
    }

    public static void dismissIfOnDisplay(int displayId) {
        synchronized (sLock) {
            PikaGlassPresentation cur = sActive;
            if (cur != null && cur.getDisplay() != null && cur.getDisplay().getDisplayId() == displayId) {
                cur.safeDismissInternal();
                sActive = null;
            }
        }
    }

    public static void dismissIfOwnedBy(Activity host) {
        synchronized (sLock) {
            PikaGlassPresentation cur = sActive;
            if (cur != null && (host == null || cur.mHostRef.get() == host)) {
                cur.safeDismissInternal();
                sActive = null;
            }
        }
    }

    public static void dismissAll() {
        synchronized (sLock) {
            PikaGlassPresentation cur = sActive;
            if (cur != null) {
                cur.safeDismissInternal();
                sActive = null;
            }
        }
    }

    private void safeDismissInternal() {
        mStarted = false;
        try {
            if (PikaNative.isLoaded()) {
                PikaNative.nativeOnGlassForegroundChanged(false);
            }
        } catch (Throwable ignored) {
        }
        try {
            if (mGlView != null) {
                mGlView.onPause();
            }
        } catch (Throwable ignored) {
        }
        try {
            if (isShowing()) {
                dismiss();
            }
        } catch (Throwable ignored) {
        }
    }

    /**
     * Strictly inspects Display.getSupportedModes() for ~72Hz.
     * Air / Air 2 / Air 2 Pro / Air 2 Ultra report 72Hz in 3D mode, whereas XREAL One / One Pro / 1S
     * only support 60Hz / 90Hz / 120Hz (forcing 72Hz FIXED_SOURCE causes DP link loss / black screen!).
     */
    public static boolean displaySupports72Hz(Display d) {
        if (d == null) return false;
        try {
            Display.Mode[] modes = d.getSupportedModes();
            if (modes != null) {
                for (Display.Mode m : modes) {
                    if (m != null && Math.abs(m.getRefreshRate() - 72.0f) < 1.5f) {
                        return true;
                    }
                }
            }
            Display.Mode cur = d.getMode();
            if (cur != null && Math.abs(cur.getRefreshRate() - 72.0f) < 1.5f) {
                return true;
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    public static boolean displaySupports3840Width(Display d) {
        if (d == null) return false;
        try {
            Display.Mode cur = d.getMode();
            if (cur != null && Math.max(cur.getPhysicalWidth(), cur.getPhysicalHeight()) >= 3840) {
                return true;
            }
            Display.Mode[] modes = d.getSupportedModes();
            if (modes != null) {
                for (Display.Mode m : modes) {
                    if (m != null && Math.max(m.getPhysicalWidth(), m.getPhysicalHeight()) >= 3840) {
                        return true;
                    }
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    public static Display.Mode selectBestGlassMode(Display d, int renderMode) {
        if (d == null) return null;
        try {
            boolean want3840 = (renderMode == PikaNative.DISPLAY_MODE_FULL_3D);
            boolean has72Hz = displaySupports72Hz(d);
            Display.Mode[] modes = d.getSupportedModes();
            if (modes == null || modes.length == 0) {
                return d.getMode();
            }
            Display.Mode best = null;
            int bestScore = Integer.MIN_VALUE;
            for (Display.Mode m : modes) {
                if (m == null) continue;
                int mw = Math.max(m.getPhysicalWidth(), m.getPhysicalHeight());
                int mh = Math.min(m.getPhysicalWidth(), m.getPhysicalHeight());
                float hz = m.getRefreshRate();
                int score = 0;

                if (want3840) {
                    if (mw >= 3840 && mh >= 1080) score += 2000;
                    else if (mw >= 1920 && mh >= 1080) score += 600;
                } else {
                    if (mw >= 1920 && mw <= 2560 && mh >= 1080) score += 2000;
                    else if (mw >= 3840 && mh >= 1080) score += 500;
                }

                if (has72Hz) {
                    if (Math.abs(hz - 72.0f) < 1.5f) score += 450;
                    else if (Math.abs(hz - 90.0f) < 1.5f) score += 260;
                    else if (hz >= 59.0f) score += 150;
                } else {
                    // XREAL One / One Pro / 1S native X1 chip modes (60Hz / 90Hz / 120Hz): never ask for 72Hz!
                    if (Math.abs(hz - 90.0f) < 1.5f) score += 420;
                    else if (hz >= 118.0f) score += 380;
                    else if (Math.abs(hz - 60.0f) < 1.5f) score += 340;
                }

                if (score > bestScore) {
                    bestScore = score;
                    best = m;
                }
            }
            return (best != null) ? best : d.getMode();
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static void lockWindowToPreferredGlassMode(Window w, Display d, int renderMode) {
        if (w == null || d == null) return;
        try {
            Display.Mode best = selectBestGlassMode(d, renderMode);
            if (best != null) {
                WindowManager.LayoutParams lp = w.getAttributes();
                lp.preferredDisplayModeId = best.getModeId();
                lp.preferredRefreshRate = best.getRefreshRate();
                if (Build.VERSION.SDK_INT >= 28) {
                    lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                }
                w.setAttributes(lp);
            }
        } catch (Throwable ignored) {
        }
    }

    public static void applySafeSurfaceFrameRate(Surface surface, Display d) {
        if (Build.VERSION.SDK_INT < 30 || surface == null || !surface.isValid()) return;
        try {
            if (displaySupports72Hz(d)) {
                surface.setFrameRate(72.0f, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
            }
            // On XREAL One / One Pro / 1S (60/90/120Hz only), intentionally skip FIXED_SOURCE 72Hz!
        } catch (Throwable ignored) {
        }
    }

    private void applyCurrentRenderModeOnUiThread() {
        try {
            Context ctx = getContext();
            int mode = PikaNative.getDisplayRenderMode(ctx);
            if (PikaNative.isLoaded()) {
                PikaNative.nativeSetDisplayRenderMode(mode);
            }
            Display d = getDisplay();
            Window w = getWindow();
            if (w != null && d != null) {
                lockWindowToPreferredGlassMode(w, d, mode);
            }
            if (mGlView != null && d != null) {
                boolean use3840 = (mode == PikaNative.DISPLAY_MODE_FULL_3D) && displaySupports3840Width(d);
                int tw = use3840 ? 3840 : 1920;
                int th = 1080;
                Display.Mode best = selectBestGlassMode(d, mode);
                if (best != null) {
                    int mw = Math.max(best.getPhysicalWidth(), best.getPhysicalHeight());
                    int mh = Math.min(best.getPhysicalWidth(), best.getPhysicalHeight());
                    if (use3840 && mw >= 3840) {
                        tw = mw;
                        th = mh;
                    } else if (!use3840 && mw >= 1920 && mw <= 2560) {
                        tw = mw;
                        th = mh;
                    }
                }
                if (tw != mSurfaceW || th != mSurfaceH) {
                    mSurfaceW = tw;
                    mSurfaceH = th;
                    mGlView.getHolder().setFixedSize(tw, th);
                }
                applySafeSurfaceFrameRate(mGlView.getHolder().getSurface(), d);
            }
        } catch (Throwable ignored) {
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        setCancelable(false);
        setCanceledOnTouchOutside(false);

        int renderMode = PikaNative.getDisplayRenderMode(getContext());
        Display d = getDisplay();
        Window w = getWindow();
        if (w != null) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                    | WindowManager.LayoutParams.FLAG_FULLSCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                    | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED
                    | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);
            w.getDecorView().setBackgroundColor(Color.BLACK);
            if (Build.VERSION.SDK_INT >= 34) {
                try {
                    w.setFrameRateBoostOnTouchEnabled(false);
                } catch (Throwable ignored) {
                }
            }
            lockWindowToPreferredGlassMode(w, d, renderMode);
        }

        mGlView = new GLSurfaceView(getContext());
        mGlView.setEGLContextClientVersion(3);
        mGlView.setEGLConfigChooser(8, 8, 8, 8, 24, 8);
        mGlView.setPreserveEGLContextOnPause(true);

        try {
            boolean use3840 = (renderMode == PikaNative.DISPLAY_MODE_FULL_3D) && displaySupports3840Width(d);
            mSurfaceW = use3840 ? 3840 : 1920;
            mSurfaceH = 1080;
            mGlView.getHolder().setFixedSize(mSurfaceW, mSurfaceH);
        } catch (Throwable ignored) {
        }

        mGlView.setRenderer(this);
        mGlView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);
        setContentView(mGlView);

        try {
            if (w != null) {
                w.getDecorView().setSystemUiVisibility(
                        View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                                | View.SYSTEM_UI_FLAG_FULLSCREEN);
            }
        } catch (Throwable ignored) {
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        mStarted = true;
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetExternalGlassesConnected(true);
            PikaNative.nativeOnGlassForegroundChanged(true);
        }
        if (mGlView != null) {
            try {
                mGlView.onResume();
            } catch (Throwable ignored) {
            }
        }
    }

    @Override
    protected void onStop() {
        mStarted = false;
        if (PikaNative.isLoaded()) {
            PikaNative.nativeOnGlassForegroundChanged(false);
        }
        if (mGlView != null) {
            try {
                mGlView.onPause();
            } catch (Throwable ignored) {
            }
        }
        super.onStop();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (PikaGamepad.handleKeyEvent(getContext(), event)) {
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (PikaGamepad.handleGenericMotionEvent(event)) {
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    public void onSurfaceCreated(GL10 gl, EGLConfig config) {
        try {
            Thread.currentThread().setName("PikachuXR-PresGL");
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_DISPLAY);
        } catch (Throwable ignored) {
        }

        try {
            if (mGlView != null) {
                applySafeSurfaceFrameRate(mGlView.getHolder().getSurface(), getDisplay());
            }
        } catch (Throwable ignored) {
        }

        Activity host = mHostRef.get();
        Context sessionCtx = (host != null) ? host : getContext();
        if (PikaNative.isLoaded() && sessionCtx != null) {
            String sp = (mServiceParams != null && !mServiceParams.isEmpty())
                    ? mServiceParams : PikaNative.getServiceParamsCached();
            PikaNative.nativeSetExternalGlassesConnected(true);
            PikaNative.nativeSetDisplayRenderMode(PikaNative.getDisplayRenderMode(sessionCtx));
            PikaNative.nativeOnGlassForegroundChanged(true);
            PikaNative.nativeOnSurfaceCreated(sessionCtx, sp);
            PikaNative.uploadModelsAndTextures(sessionCtx);
            PikaNative.nativeInitSession(sessionCtx, sp);
        }
    }

    @Override
    public void onSurfaceChanged(GL10 gl, int width, int height) {
        if (width > 0 && height > 0) {
            mSurfaceW = width;
            mSurfaceH = height;
        }
        Log.i(TAG, "[Presentation] onSurfaceChanged: " + mSurfaceW + "x" + mSurfaceH
                + " mode=" + PikaNative.getDisplayRenderMode(getContext()));
    }

    @Override
    public void onDrawFrame(GL10 gl) {
        if (!PikaNative.isLoaded()) return;
        Activity host = mHostRef.get();
        Context appCtx = (host != null) ? host.getApplicationContext() : getContext().getApplicationContext();
        PikaNative.pollAndReloadUiTexturesIfNeeded(appCtx);
        PikaNative.nativeRenderStereoFrame(mSurfaceW, mSurfaceH);
        PikaScreenshotHelper.onGlassesGlFrameRendered(appCtx, mSurfaceW, mSurfaceH);
        com.xreal.sparrow.util.XrGameRecorderRelay.onGlFrameRendered(appCtx, mSurfaceW, mSurfaceH);
        PikaVoiceCommander.syncWithBattleState(appCtx, PikaNative.nativeIsBattleActive());
        int ev = PikaNative.nativePollPendingEvent();
        if (ev != 0) {
            int type = (ev >> 8) & 0xFF;
            PikaNative.dispatchFeedback(appCtx, ev);
            if (type == 4 && host != null) {
                host.runOnUiThread(() -> PikaGlassActivity.finishGlassSessionAndReturnToAr(appCtx));
            }
        }
    }
}
