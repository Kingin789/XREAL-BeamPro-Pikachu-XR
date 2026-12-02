package com.xreal.pikachuxr;

import android.app.Activity;
import android.app.ActivityOptions;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.opengl.GLSurfaceView;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * Dedicated Opaque Secondary-Display OpenGL ES 3.0 Glasses Activity (for non-Beam-Pro phones
 * with ported com.xreal.evapro.nebula such as OnePlus 13, pushing LaunchSpaceAcrivity into onStop()
 * to release USB Interface 2 cleanly).
 *
 * - Strictly blocks virtual/non-physical displays & genuine Beam Pro (which uses PikaGlassPresentation).
 * - XREAL One / One Pro / 1S safe: checks Display.getSupportedModes() before requesting 72Hz.
 * - Supports live 3-mode switching (0=3840 Full 3D, 1=1920 Half 3D, 2=1920 Single 2D Spatial).
 */
public class PikaGlassActivity extends Activity implements GLSurfaceView.Renderer {
    private static final String TAG = "PikachuXR";
    private static volatile PikaGlassActivity sInstance;
    private static volatile boolean sExiting = false;

    private final Handler mUiHandler = new Handler(Looper.getMainLooper());
    private GLSurfaceView mGlView;
    private String mServiceParams = "";
    private int mSurfaceW = 3840;
    private int mSurfaceH = 1080;
    private volatile boolean mWindowStopped = false;

    public static PikaGlassActivity getActiveInstance() {
        final PikaGlassActivity inst = sInstance;
        return (inst != null && !sExiting && !inst.isFinishing()) ? inst : null;
    }

    public static boolean isShowingOnGlasses() {
        final PikaGlassActivity inst = sInstance;
        return inst != null && !sExiting && !inst.isFinishing() && !inst.isDestroyed() && !inst.mWindowStopped;
    }

    public static void retireIfActive() {
        final PikaGlassActivity inst = sInstance;
        if (inst != null && !inst.isFinishing()) {
            try {
                inst.runOnUiThread(() -> {
                    try { inst.finish(); } catch (Throwable ignored) {}
                });
            } catch (Throwable ignored) {
            }
        }
    }

    public static void retryInitIfActive() {
        final PikaGlassActivity inst = sInstance;
        if (inst != null && !sExiting && !inst.isFinishing() && PikaNative.isLoaded()) {
            try {
                PikaNative.nativeInitSession(inst, inst.mServiceParams);
            } catch (Throwable t) {
                Log.w(TAG, "retryInitIfActive notice: " + t.getMessage());
            }
        } else {
            PikaGlassPresentation.retryInitIfActive();
        }
    }

    public static void syncActiveRenderMode() {
        final PikaGlassActivity inst = sInstance;
        if (inst != null && !sExiting && !inst.isFinishing()) {
            inst.runOnUiThread(inst::applyCurrentRenderModeOnUiThread);
        }
    }

    public static synchronized void finishGlassSessionAndReturnToAr(Context ctx) {
        if (sExiting) return;
        sExiting = true;
        PikaVoiceCommander.forceStop();
        PikaGlassPresentation.dismissAll();
        PikaMrControlActivity.dismissActivePresentation();

        try {
            if (PikaNative.isLoaded()) {
                PikaNative.nativeSetExternalGlassesConnected(false);
                PikaNative.stopSessionCleanly();
            }
        } catch (Throwable ignored) {
        }

        int glassDisplayId = -1;
        final PikaGlassActivity inst = sInstance;
        if (inst != null) {
            try {
                if (Build.VERSION.SDK_INT >= 30 && inst.getDisplay() != null) {
                    glassDisplayId = inst.getDisplay().getDisplayId();
                }
                inst.runOnUiThread(() -> {
                    try {
                        inst.finish();
                    } catch (Throwable ignored) {
                    }
                });
            } catch (Throwable ignored) {
            }
        }

        if (glassDisplayId < 0 && ctx != null) {
            glassDisplayId = PikaEntryActivity.findExternalXrealDisplayId(ctx);
        }

        // On genuine Beam Pro, Presentation dismissal cleanly restores NebulaOS without touching NRFakeActivity!
        if (ctx != null && !PikaEntryActivity.isGenuineXrealBeamProDevice()) {
            String srv = com.xreal.sparrow.util.ServerNameHelper.resolveInstalledNrServerPackage(ctx);
            if ("com.universal.xrbase".equals(srv)) {
                try {
                    Intent xrb = ctx.getPackageManager().getLaunchIntentForPackage("com.universal.xrbase");
                    if (xrb != null) {
                        xrb.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                        ctx.startActivity(xrb);
                    }
                } catch (Throwable ignored) {
                }
            } else if ("com.xreal.evapro.nebula".equals(srv)) {
                boolean launched = false;
                if (glassDisplayId > 0) {
                    try {
                        Intent arIntent = new Intent();
                        arIntent.setComponent(new ComponentName(
                                "com.xreal.evapro.nebula",
                                "ai.nreal.activitylife.NRFakeActivity"));
                        arIntent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                                | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                                | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                        if (Build.VERSION.SDK_INT >= 26) {
                            ActivityOptions opts = ActivityOptions.makeBasic();
                            opts.setLaunchDisplayId(glassDisplayId);
                            ctx.startActivity(arIntent, opts.toBundle());
                            launched = true;
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "Return to NRFakeActivity notice: " + t.getMessage());
                    }
                }

                if (!launched) {
                    try {
                        Intent neb = ctx.getPackageManager().getLaunchIntentForPackage("com.xreal.evapro.nebula");
                        if (neb != null) {
                            neb.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                            ctx.startActivity(neb);
                        }
                    } catch (Throwable ignored) {
                    }
                }
            }
        }

        PikaMrControlActivity.finishControllerInstance();
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onCreate(Bundle savedInstanceState) {
        PikaDiagnostics.installCrashGuard(this);
        PikaNative.injectHexagonDspEnv(this);
        PikaNative.ensureLoaded(this);
        PikaNative.prewarmAudioAsync(this);

        super.onCreate(savedInstanceState);

        Display curDisp = (Build.VERSION.SDK_INT >= 30) ? getDisplay() : getWindowManager().getDefaultDisplay();
        if (PikaEntryActivity.isGenuineXrealBeamProDevice()
                || PikaEntryActivity.isVirtualOrNonPhysicalDisplay(curDisp)) {
            PikaDiagnostics.recordBreadcrumb("Blocked PikaGlassActivity on virtual/BeamPro display="
                    + (curDisp != null ? curDisp.getDisplayId() : -1));
            PikaMrControlActivity.ensureVisibleOnPhoneDisplay(getApplicationContext(), getIntent(),
                    PikaEntryActivity.findExternalXrealDisplayId(this));
            finish();
            overridePendingTransition(0, 0);
            return;
        }

        PikaGlassPresentation.dismissAll();
        sInstance = this;
        sExiting = false;
        setVolumeControlStream(android.media.AudioManager.STREAM_MUSIC);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
            try {
                setShowWhenLocked(true);
            } catch (Throwable ignored) {
            }
        }
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        try {
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        } catch (Throwable ignored) {
        }

        Intent intent = getIntent();
        if (intent != null) {
            String p = PikaNative.extractServiceParamsFromIntent(intent);
            if (!p.isEmpty()) {
                mServiceParams = p;
                PikaNative.setServiceParamsCached(p);
            }
        }
        if (mServiceParams == null || mServiceParams.isEmpty()) {
            mServiceParams = PikaNative.getServiceParamsCached();
        }
        int renderMode = PikaNative.getDisplayRenderMode(this);
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetExternalGlassesConnected(true);
            PikaNative.nativeSetDisplayRenderMode(renderMode);
            try {
                PikaNative.nativeInitSession(this, mServiceParams);
            } catch (Throwable t) {
                Log.w(TAG, "nativeInitSession notice: " + t.getMessage());
            }
        }

        Window w = getWindow();
        if (w != null) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                    | WindowManager.LayoutParams.FLAG_FULLSCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
            w.getDecorView().setBackgroundColor(Color.BLACK);
            w.setStatusBarColor(Color.BLACK);
            w.setNavigationBarColor(Color.BLACK);
            if (Build.VERSION.SDK_INT >= 29) {
                try {
                    w.setNavigationBarContrastEnforced(false);
                } catch (Throwable ignored) {
                }
            }
            if (Build.VERSION.SDK_INT >= 34) {
                try {
                    w.setFrameRateBoostOnTouchEnabled(false);
                } catch (Throwable ignored) {
                }
            }
            PikaGlassPresentation.lockWindowToPreferredGlassMode(w, curDisp, renderMode);
        }

        mGlView = new GLSurfaceView(this);
        mGlView.setEGLContextClientVersion(3);
        mGlView.setEGLConfigChooser(8, 8, 8, 8, 24, 8);
        mGlView.setPreserveEGLContextOnPause(true);
        try {
            boolean use3840 = (renderMode == PikaNative.DISPLAY_MODE_FULL_3D)
                    && PikaGlassPresentation.displaySupports3840Width(curDisp);
            mSurfaceW = use3840 ? 3840 : 1920;
            mSurfaceH = 1080;
            mGlView.getHolder().setFixedSize(mSurfaceW, mSurfaceH);
        } catch (Throwable ignored) {
        }
        mGlView.setRenderer(this);
        mGlView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);
        setContentView(mGlView);

        hideSystemBars();
        final int myDispId = (curDisp != null) ? curDisp.getDisplayId() : -1;
        PikaDiagnostics.recordBreadcrumb("PikaGlassActivity started on displayId=" + myDispId
                + " has72Hz=" + PikaGlassPresentation.displaySupports72Hz(curDisp));
        Log.i(TAG, "PikaGlassActivity started on displayId=" + myDispId);

        if (myDispId > 0) {
            mUiHandler.postDelayed(() -> {
                if (!sExiting && !isFinishing()) {
                    PikaMrControlActivity.ensureVisibleOnPhoneDisplay(getApplicationContext(), myDispId);
                }
            }, 180L);
        }
    }

    @SuppressWarnings("deprecation")
    private void applyCurrentRenderModeOnUiThread() {
        try {
            int mode = PikaNative.getDisplayRenderMode(this);
            if (PikaNative.isLoaded()) {
                PikaNative.nativeSetDisplayRenderMode(mode);
            }
            Display d = (Build.VERSION.SDK_INT >= 30) ? getDisplay() : getWindowManager().getDefaultDisplay();
            Window w = getWindow();
            if (w != null && d != null) {
                PikaGlassPresentation.lockWindowToPreferredGlassMode(w, d, mode);
            }
            if (mGlView != null && d != null) {
                boolean use3840 = (mode == PikaNative.DISPLAY_MODE_FULL_3D)
                        && PikaGlassPresentation.displaySupports3840Width(d);
                int tw = use3840 ? 3840 : 1920;
                int th = 1080;
                if (tw != mSurfaceW || th != mSurfaceH) {
                    mSurfaceW = tw;
                    mSurfaceH = th;
                    mGlView.getHolder().setFixedSize(tw, th);
                }
                PikaGlassPresentation.applySafeSurfaceFrameRate(mGlView.getHolder().getSurface(), d);
            }
        } catch (Throwable ignored) {
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        sInstance = this;
        sExiting = false;
        mWindowStopped = false;
        if (intent != null) {
            String p = PikaNative.extractServiceParamsFromIntent(intent);
            if (!p.isEmpty()) {
                mServiceParams = p;
                PikaNative.setServiceParamsCached(p);
                PikaNative.nativeInitSession(this, mServiceParams);
            }
        }
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        try {
            View decor = getWindow().getDecorView();
            decor.setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_FULLSCREEN);
        } catch (Throwable ignored) {
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (PikaGamepad.handleKeyEvent(this, event)) {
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
    @SuppressWarnings("deprecation")
    public void onSurfaceCreated(GL10 gl, EGLConfig config) {
        try {
            Thread.currentThread().setName("PikachuXR-GL");
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_DISPLAY);
        } catch (Throwable ignored) {
        }

        try {
            Display d = (Build.VERSION.SDK_INT >= 30) ? getDisplay() : getWindowManager().getDefaultDisplay();
            if (mGlView != null) {
                PikaGlassPresentation.applySafeSurfaceFrameRate(mGlView.getHolder().getSurface(), d);
            }
        } catch (Throwable ignored) {
        }

        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetExternalGlassesConnected(true);
            PikaNative.nativeSetDisplayRenderMode(PikaNative.getDisplayRenderMode(PikaGlassActivity.this));
            PikaNative.nativeOnSurfaceCreated(PikaGlassActivity.this, mServiceParams);
            PikaNative.uploadModelsAndTextures(PikaGlassActivity.this);
            PikaNative.nativeInitSession(PikaGlassActivity.this, mServiceParams);
        }
    }

    @Override
    public void onSurfaceChanged(GL10 gl, int width, int height) {
        mSurfaceW = (width > 0) ? width : 3840;
        mSurfaceH = (height > 0) ? height : 1080;
        Log.i(TAG, "PikaGlassActivity onSurfaceChanged: " + mSurfaceW + "x" + mSurfaceH);
    }

    @Override
    public void onDrawFrame(GL10 gl) {
        if (!PikaNative.isLoaded()) return;
        PikaNative.pollAndReloadUiTexturesIfNeeded(getApplicationContext());
        PikaNative.nativeRenderStereoFrame(mSurfaceW, mSurfaceH);
        PikaScreenshotHelper.onGlassesGlFrameRendered(getApplicationContext(), mSurfaceW, mSurfaceH);
        com.xreal.sparrow.util.XrGameRecorderRelay.onGlFrameRendered(getApplicationContext(), mSurfaceW, mSurfaceH);
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), PikaNative.nativeIsBattleActive());
        int ev = PikaNative.nativePollPendingEvent();
        if (ev != 0) {
            int type = (ev >> 8) & 0xFF;
            PikaNative.dispatchFeedback(getApplicationContext(), ev);
            if (type == 4) {
                runOnUiThread(() -> finishGlassSessionAndReturnToAr(getApplicationContext()));
            }
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        sInstance = this;
        sExiting = false;
        mWindowStopped = false;
    }

    @Override
    protected void onResume() {
        super.onResume();
        sInstance = this;
        sExiting = false;
        mWindowStopped = false;
        hideSystemBars();
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetExternalGlassesConnected(true);
            PikaNative.nativeOnGlassForegroundChanged(true);
        }
        if (mGlView != null) {
            mGlView.onResume();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
    }

    @Override
    protected void onStop() {
        mWindowStopped = true;
        if (PikaNative.isLoaded()) {
            PikaNative.nativeOnGlassForegroundChanged(false);
        }
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        mUiHandler.removeCallbacksAndMessages(null);
        if (sInstance == this) {
            sInstance = null;
        }
        super.onDestroy();
    }
}
