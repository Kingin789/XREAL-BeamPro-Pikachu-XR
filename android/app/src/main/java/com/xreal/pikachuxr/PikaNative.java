package com.xreal.pikachuxr;

import android.Manifest;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetFileDescriptor;
import com.xreal.sparrow.util.ServerNameHelper;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapRegionDecoder;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.SoundPool;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.system.Os;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.lang.ref.WeakReference;
import java.util.ArrayDeque;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Random;
import java.util.Set;

/**
 * Native OpenGL ES 3.0 + NRSDK 6DoF & Bare-Hand Skeletal Character Engine Bridge.
 * Package: com.xreal.pikachuxr (100% isolated & coexists with com.xreal.starhandxr & com.xreal.solarorb)
 */
public final class PikaNative {
    private static final String TAG = "PikachuXR";

    public static final int DISPLAY_MODE_FULL_3D   = 0; // 3840x1080 全宽3D SBS
    public static final int DISPLAY_MODE_HALF_3D   = 1; // 1920x1080 半宽3D SBS
    public static final int DISPLAY_MODE_SINGLE_2D = 2; // 1920x1080 2D空间单屏

    private static volatile boolean sDspEnvInjected = false;
    private static volatile boolean sLoaded = false;
    private static volatile String sNebulaLibDir = "";
    private static volatile String sNebulaStageDir = "";
    private static volatile String sLastServiceParams = "";
    private static volatile String sInitialServiceParams = "";
    private static volatile boolean sXrealOneLegacyBypassActive = false;

    private static HandlerThread sSessionThread;
    private static Handler sSessionHandler;
    private static volatile WeakReference<Context> sActiveSessionCtxRef = new WeakReference<>(null);
    private static volatile boolean sSessionLoopWanted = false;
    private static volatile int sSessionGeneration = 0;

    private PikaNative() {}

    /**
     * Iron Law 2: Injects Nebula's arm64 nativeLibraryDir into ADSP_LIBRARY_PATH & CDSP_LIBRARY_PATH
     * before loading native libraries so Snapdragon 8 Gen 2 (V73) & 8 Elite (V79) discover QNN/SNPE skels.
     */
    public static synchronized void injectHexagonDspEnv(Context ctx) {
        if (sDspEnvInjected) return;
        try {
            Set<String> dirs = new LinkedHashSet<>();
            String bestNebulaArm64 = "";

            if (ctx != null) {
                String[] nebulaPkgs = new String[]{
                        "dev.spacedesk.next",
                        "com.universal.xrbase",
                        "com.xreal.evapro.nebula",
                        "com.xreal.evapro.store",
                        "ai.nreal.evapro.nebula",
                        "ai.nreal.nebula.universal",
                        "ai.nreal.nebula.mainland",
                        "com.nreal.glasses",
                        "com.xreal.companion"
                };
                for (String pkg : nebulaPkgs) {
                    try {
                        ApplicationInfo nebInfo = ctx.getPackageManager().getApplicationInfo(pkg, 0);
                        if (nebInfo != null) {
                            if (nebInfo.nativeLibraryDir != null && !nebInfo.nativeLibraryDir.isEmpty()) {
                                File f = new File(nebInfo.nativeLibraryDir);
                                if (f.isDirectory()) {
                                    dirs.add(f.getAbsolutePath());
                                    if (bestNebulaArm64.isEmpty()) bestNebulaArm64 = f.getAbsolutePath();
                                }
                            }
                            if (nebInfo.sourceDir != null && !nebInfo.sourceDir.isEmpty()) {
                                File parent = new File(nebInfo.sourceDir).getParentFile();
                                if (parent != null) {
                                    File arm64 = new File(parent, "lib/arm64");
                                    if (arm64.isDirectory()) {
                                        dirs.add(arm64.getAbsolutePath());
                                        if (bestNebulaArm64.isEmpty()) bestNebulaArm64 = arm64.getAbsolutePath();
                                    }
                                }
                            }
                        }
                    } catch (Throwable ignored) {
                    }
                }

                String[] sysNebulaDirs = new String[]{
                        "/system/app/com.xreal.evapro.nebula/lib/arm64",
                        "/system/priv-app/com.xreal.evapro.nebula/lib/arm64",
                        "/system/priv-app/Nebula/lib/arm64",
                        "/system/app/Nebula/lib/arm64",
                        "/product/app/com.xreal.evapro.nebula/lib/arm64",
                        "/product/priv-app/com.xreal.evapro.nebula/lib/arm64",
                        "/product/priv-app/Nebula/lib/arm64",
                        "/system_ext/app/com.xreal.evapro.nebula/lib/arm64",
                        "/system_ext/priv-app/com.xreal.evapro.nebula/lib/arm64",
                        "/system_ext/priv-app/Nebula/lib/arm64",
                        "/vendor/priv-app/Nebula/lib/arm64"
                };
                for (String sd : sysNebulaDirs) {
                    try {
                        File f = new File(sd);
                        if (f.isDirectory()) {
                            dirs.add(f.getAbsolutePath());
                            if (bestNebulaArm64.isEmpty()) bestNebulaArm64 = f.getAbsolutePath();
                        }
                    } catch (Throwable ignored) {
                    }
                }

                try {
                    File dataApp = new File("/data/app");
                    File[] topDirs = dataApp.listFiles();
                    if (topDirs != null) {
                        outer:
                        for (File d1 : topDirs) {
                            if (!d1.isDirectory()) continue;
                            if (d1.getName().contains("evapro.nebula")) {
                                File arm64 = new File(d1, "lib/arm64");
                                if (arm64.isDirectory()) {
                                    dirs.add(arm64.getAbsolutePath());
                                    if (bestNebulaArm64.isEmpty()) bestNebulaArm64 = arm64.getAbsolutePath();
                                    break;
                                }
                            }
                            File[] subDirs = d1.listFiles();
                            if (subDirs != null) {
                                for (File d2 : subDirs) {
                                    if (d2.isDirectory() && d2.getName().contains("evapro.nebula")) {
                                        File arm64 = new File(d2, "lib/arm64");
                                        if (arm64.isDirectory()) {
                                            dirs.add(arm64.getAbsolutePath());
                                            if (bestNebulaArm64.isEmpty()) bestNebulaArm64 = arm64.getAbsolutePath();
                                            break outer;
                                        }
                                    }
                                }
                            }
                        }
                    }
                } catch (Throwable ignored) {
                }

                String ownLibDir = ctx.getApplicationInfo().nativeLibraryDir;
                if (ownLibDir != null && !ownLibDir.isEmpty()) {
                    dirs.add(ownLibDir);
                }

                try {
                    File stageDir = new File(ctx.getFilesDir(), "nebula_arm64");
                    if (!stageDir.exists()) stageDir.mkdirs();
                    sNebulaStageDir = stageDir.getAbsolutePath();
                    dirs.add(sNebulaStageDir);
                } catch (Throwable ignored) {
                }
            }

            if (!bestNebulaArm64.isEmpty()) {
                sNebulaLibDir = bestNebulaArm64;
            }

            String existing = Os.getenv("ADSP_LIBRARY_PATH");
            if (existing != null && !existing.isEmpty()) {
                for (String part : existing.split(";")) {
                    if (!part.isEmpty()) dirs.add(part);
                }
            }

            String[] stdDspDirs = new String[]{
                    "/vendor/lib/rfsa/adsp",
                    "/vendor/dsp/cdsp",
                    "/vendor/dsp/dsp",
                    "/vendor/dsp/images",
                    "/odm/lib/rfsa/adsp",
                    "/system/lib/rfsa/adsp",
                    "/system/vendor/lib/rfsa/adsp",
                    "/dsp"
            };
            for (String d : stdDspDirs) dirs.add(d);

            StringBuilder sb = new StringBuilder();
            for (String d : dirs) {
                if (sb.length() > 0) sb.append(';');
                sb.append(d);
            }

            String fullDspPath = sb.toString();
            Os.setenv("ADSP_LIBRARY_PATH", fullDspPath, true);
            Os.setenv("CDSP_LIBRARY_PATH", fullDspPath, true);
            sDspEnvInjected = true;
            Log.i(TAG, "Injected Hexagon DSP ADSP_LIBRARY_PATH=" + fullDspPath + " nebulaArm64=" + sNebulaLibDir);
        } catch (Throwable t) {
            Log.w(TAG, "injectHexagonDspEnv notice: " + t.getMessage());
        }
    }

    private static synchronized Handler getSessionHandler() {
        if (sSessionHandler == null) {
            sSessionThread = new HandlerThread("PikachuXR-NRSDK-Session");
            sSessionThread.start();
            sSessionHandler = new Handler(sSessionThread.getLooper());
        }
        return sSessionHandler;
    }

    public static synchronized boolean ensureLoaded(Context ctx) {
        injectHexagonDspEnv(ctx);
        initVoiceSoundPool(ctx);
        if (sLoaded) {
            return true;
        }
        try {
            if (ctx != null && (sNebulaStageDir == null || sNebulaStageDir.isEmpty())) {
                File stageDir = new File(ctx.getFilesDir(), "nebula_arm64");
                if (!stageDir.exists()) stageDir.mkdirs();
                sNebulaStageDir = stageDir.getAbsolutePath();
            }
            try { System.loadLibrary("c++_shared"); } catch (Throwable ignored) {}
            try { System.loadLibrary("nr_libusb"); } catch (Throwable ignored) {}
            try { System.loadLibrary("nr_loader"); } catch (Throwable ignored) {}
            System.loadLibrary("pikachu_mr");
            sLoaded = true;
            Log.i(TAG, "Loaded libpikachu_mr.so (48-Bone Pikachu + Auto-Rigged Non-Humanoid Engine) successfully");
            if (sNebulaStageDir != null && !sNebulaStageDir.isEmpty()) {
                nativeSetNebulaStageDir(sNebulaStageDir);
            }
            if (sNebulaLibDir != null && !sNebulaLibDir.isEmpty()) {
                nativeSetNebulaLibDir(sNebulaLibDir);
            }
            if (!sLastServiceParams.isEmpty()) {
                nativeSetServiceParams(sLastServiceParams);
            }
            if (ctx != null) {
                nativeSetPreferNoElectrochromic(isPreferNoElectrochromic(ctx));
                nativeSetDisplayRenderMode(getDisplayRenderMode(ctx));
            }
        } catch (Throwable t) {
            Log.e(TAG, "Failed to load libpikachu_mr.so", t);
        }
        return sLoaded;
    }

    public static boolean isLoaded() {
        return sLoaded;
    }

    public static boolean isXrealOneLegacyBypassActive() {
        return sXrealOneLegacyBypassActive;
    }

    public static boolean isUsbDeviceXrealOneSeries(UsbDevice d) {
        if (d == null || d.getVendorId() != 0x3318) return false;
        int pid = d.getProductId();
        if (pid >= 0x0435 && pid <= 0x043F) {
            return true;
        }
        String prod = (d.getProductName() != null) ? d.getProductName().toUpperCase(Locale.US) : "";
        return prod.contains("XREAL ONE") || prod.contains("ONE PRO") || prod.contains("XREAL 1S");
    }

    public static boolean isXrealOneSeriesUsbConnected(Context ctx) {
        if (ctx == null) return false;
        try {
            UsbManager um = (UsbManager) ctx.getSystemService(Context.USB_SERVICE);
            if (um == null) return false;
            Map<String, UsbDevice> map = um.getDeviceList();
            if (map == null || map.isEmpty()) return false;
            for (UsbDevice d : map.values()) {
                if (isUsbDeviceXrealOneSeries(d)) {
                    return true;
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    private static boolean hasLogcatMcuProperty37Error() {
        try {
            String tail = PikaDiagnostics.readCurrentPidLogcatTail(110);
            return tail.contains("Set Property 37 error") || tail.contains("Property 37 error");
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static void triggerXrealOneMcuBypassAndNotify(Context ctx, String reason) {
        if (sXrealOneLegacyBypassActive) return;
        sXrealOneLegacyBypassActive = true;
        PikaDiagnostics.recordBreadcrumb("XREAL One X1 MCU Bypass activated: " + reason);
        Log.w(TAG, "[XREAL One X1 Guard] Releasing legacy NRSDK USB MCU (" + reason + ") so built-in X1 3DoF/OSD stays unlocked");
        stopSessionCleanly();
        PikaMrControlActivity.notifyXrealOneDetectedFromAnyThread(reason);
    }

    public static boolean isCameraPermissionGranted(Context ctx) {
        if (ctx == null || Build.VERSION.SDK_INT < 23) return true;
        try {
            return ctx.checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
        } catch (Throwable ignored) {
            return true;
        }
    }

    public static String extractServiceParamsFromIntent(Intent intent) {
        if (intent == null) return "";
        try {
            String p = intent.getStringExtra("common_service_params");
            if (p != null && !p.isEmpty()) return p;
            p = intent.getStringExtra("nr_service_params");
            if (p != null && !p.isEmpty()) return p;
        } catch (Throwable ignored) {
        }
        return "";
    }

    public static void setServiceParamsCached(String params) {
        String clean = (params != null) ? params : "";
        sLastServiceParams = clean;
        if (!clean.isEmpty()) {
            sInitialServiceParams = clean;
        }
        if (sLoaded) {
            nativeSetServiceParams(clean);
        }
    }

    public static String getServiceParamsCached() {
        return sLastServiceParams != null ? sLastServiceParams : "";
    }

    public static void nativeInitSession(Context context, String serviceParams) {
        if (context != null && !sLoaded) {
            ensureLoaded(context);
        }
        if (!sLoaded || context == null) return;
        if (serviceParams != null && !serviceParams.isEmpty()) {
            setServiceParamsCached(serviceParams);
        } else if (sLastServiceParams.isEmpty() && !sInitialServiceParams.isEmpty()) {
            setServiceParamsCached(sInitialServiceParams);
        }

        // XREAL One / One Pro / 1S (built-in X1 spatial chip) anti-OSD-lockout on non-Beam-Pro hosts:
        if (!PikaEntryActivity.isGenuineXrealBeamProDevice()) {
            if (isXrealOneSeriesUsbConnected(context)) {
                triggerXrealOneMcuBypassAndNotify(context, "USB VID=0x3318 XREAL One / X1 detected");
                return;
            }
            sXrealOneLegacyBypassActive = false;
        }

        PikaGlassActivity activeGlass = PikaGlassActivity.getActiveInstance();
        android.app.Activity presHost = PikaGlassPresentation.getActiveHostActivity();
        Context sessionCtx = (activeGlass != null) ? activeGlass : ((presHost != null) ? presHost : context);
        sActiveSessionCtxRef = new WeakReference<>(sessionCtx);
        sSessionLoopWanted = true;
        final int gen = ++sSessionGeneration;
        final String sp = getServiceParamsCached();
        nativePrepareSession(sp);

        Handler h = getSessionHandler();
        h.removeCallbacksAndMessages(null);
        scheduleSessionAttempt(h, gen, 0, 0L);

        // Self-check logcat at 1.7s & 3.8s for XREAL One MCU "Set Property 37 error"
        if (!PikaEntryActivity.isGenuineXrealBeamProDevice()) {
            final WeakReference<Context> ctxRef = new WeakReference<>(context.getApplicationContext());
            h.postDelayed(() -> {
                if (gen == sSessionGeneration && !sXrealOneLegacyBypassActive && hasLogcatMcuProperty37Error()) {
                    triggerXrealOneMcuBypassAndNotify(ctxRef.get(), "Logcat Set Property 37 error @1.7s");
                }
            }, 1700L);
            h.postDelayed(() -> {
                if (gen == sSessionGeneration && !sXrealOneLegacyBypassActive && hasLogcatMcuProperty37Error()) {
                    triggerXrealOneMcuBypassAndNotify(ctxRef.get(), "Logcat Set Property 37 error @3.8s");
                }
            }, 3800L);
        }
    }

    private static void scheduleSessionAttempt(final Handler h, final int gen, final int attempt, long delayMs) {
        h.postDelayed(() -> {
            if (!sSessionLoopWanted || gen != sSessionGeneration || !sLoaded || sXrealOneLegacyBypassActive) return;
            PikaGlassActivity activeGlass = PikaGlassActivity.getActiveInstance();
            android.app.Activity presHost = PikaGlassPresentation.getActiveHostActivity();
            Context ctx = (activeGlass != null) ? activeGlass
                    : ((presHost != null) ? presHost : sActiveSessionCtxRef.get());
            if (ctx == null) return;

            // Suspend retry counter while CAMERA permission prompt is open (do NOT clear common_service_params!)
            if (!isCameraPermissionGranted(ctx) && attempt < 40) {
                scheduleSessionAttempt(h, gen, attempt, 550L);
                return;
            }

            boolean glassSurfaceReady = (activeGlass != null)
                    || PikaGlassPresentation.isShowingOnGlasses()
                    || (ctx instanceof PikaGlassActivity);
            if (!glassSurfaceReady && PikaEntryActivity.hasExternalXrealDisplay(ctx) && attempt < 10) {
                scheduleSessionAttempt(h, gen, attempt + 1, 150L);
                return;
            }

            if (attempt == 3 && !getServiceParamsCached().isEmpty()) {
                Log.i(TAG, "Clearing stale service_params on attempt 3 for standalone Nebula Acceptor attach");
                sLastServiceParams = "";
                nativeSetServiceParams("");
            }
            boolean ok = false;
            try {
                ServerNameHelper.GetServerName(ctx);
                ok = nativeTryStartSessionSync(ctx, getServiceParamsCached());
            } catch (Throwable t) {
                Log.w(TAG, "nativeTryStartSessionSync error: " + t.getMessage());
            }
            if (ok || !sSessionLoopWanted || gen != sSessionGeneration) return;
            long nextDelay = (attempt < 14) ? 480L : 2000L;
            scheduleSessionAttempt(h, gen, attempt + 1, nextDelay);
        }, delayMs);
    }

    public static void ensureSessionActiveOrRetry(Context context) {
        if (context == null || sXrealOneLegacyBypassActive) return;
        if (!sLoaded) {
            ensureLoaded(context);
        }
        if (!sLoaded) return;
        PikaGlassActivity activeGlass = PikaGlassActivity.getActiveInstance();
        android.app.Activity presHost = PikaGlassPresentation.getActiveHostActivity();
        boolean glassReady = (activeGlass != null)
                || PikaGlassPresentation.isShowingOnGlasses()
                || (context instanceof PikaGlassActivity);
        if (!glassReady && PikaEntryActivity.hasExternalXrealDisplay(context)) {
            return;
        }
        Context targetCtx = (activeGlass != null) ? activeGlass : ((presHost != null) ? presHost : context);
        try {
            if (!nativeIsPerceptionActive()) {
                nativeInitSession(targetCtx, getServiceParamsCached());
            }
        } catch (Throwable t) {
            Log.w(TAG, "ensureSessionActiveOrRetry notice: " + t.getMessage());
        }
    }

    public static void stopSessionCleanly() {
        sSessionLoopWanted = false;
        sSessionGeneration++;
        sActiveSessionCtxRef = new WeakReference<>(null);
        if (sSessionHandler != null) {
            sSessionHandler.removeCallbacksAndMessages(null);
        }
        if (sLoaded) {
            try {
                nativeStopSession();
            } catch (Throwable ignored) {
            }
        }
    }

    private static final String PREFS_NAME = "pikachu_xr_prefs";
    private static final String KEY_PREFER_NO_EC = "prefer_no_electrochromic";
    private static final String KEY_DISPLAY_RENDER_MODE = "display_render_mode";

    public static int getDisplayRenderMode(Context ctx) {
        if (ctx == null) return DISPLAY_MODE_FULL_3D;
        try {
            int m = ctx.getApplicationContext()
                    .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                    .getInt(KEY_DISPLAY_RENDER_MODE, DISPLAY_MODE_FULL_3D);
            return Math.max(0, Math.min(2, m));
        } catch (Throwable ignored) {
            return DISPLAY_MODE_FULL_3D;
        }
    }

    public static void setDisplayRenderMode(Context ctx, int mode) {
        int clamped = Math.max(0, Math.min(2, mode));
        if (ctx != null) {
            try {
                ctx.getApplicationContext()
                        .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                        .edit()
                        .putInt(KEY_DISPLAY_RENDER_MODE, clamped)
                        .apply();
            } catch (Throwable ignored) {
            }
        }
        if (sLoaded) {
            nativeSetDisplayRenderMode(clamped);
        }
        PikaGlassPresentation.syncActiveRenderMode();
        PikaGlassActivity.syncActiveRenderMode();
    }

    public static boolean isPreferNoElectrochromic(Context ctx) {
        if (ctx == null) {
            return sLoaded ? nativeIsPreferNoElectrochromic() : true;
        }
        try {
            return ctx.getApplicationContext()
                    .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                    .getBoolean(KEY_PREFER_NO_EC, true);
        } catch (Throwable ignored) {
            return true;
        }
    }

    public static void setPreferNoElectrochromic(Context ctx, boolean preferNoEc) {
        if (ctx != null) {
            try {
                ctx.getApplicationContext()
                        .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                        .edit()
                        .putBoolean(KEY_PREFER_NO_EC, preferNoEc)
                        .apply();
            } catch (Throwable ignored) {
            }
        }
        if (sLoaded) {
            nativeSetPreferNoElectrochromic(preferNoEc);
        }
    }

    // ========================================================================
    // JNI Declarations (Implemented in pikachu_mr.cpp — verified 1:1 post-build!)
    // ========================================================================
    public static native void nativeSetNebulaStageDir(String dir);
    public static native void nativeSetNebulaLibDir(String dir);
    public static native void nativeSetServiceParams(String params);
    public static native void nativePrepareSession(String serviceParams);
    public static native boolean nativeTryStartSessionSync(Context context, String serviceParams);
    public static native void nativeOnSurfaceCreated(Context context, String serviceParams);
    public static native void nativeLoadFeelConfig(String configText);
    public static native void nativeUploadModelBytes(int modelSlot, byte[] pkmrBytes);
    public static native void nativeUploadTexture(int category, int index, Bitmap bitmap);
    public static native boolean nativeAllocEmptyTexture2D(int category, int index, int width, int height);
    public static native void nativeUploadTextureSubImage(int category, int index, int xoff, int yoff, Bitmap bitmap);
    public static native void nativeFinalizeTextureMipmaps(int category, int index);
    public static native void nativeRenderStereoFrame(int width, int height);
    public static native void nativeRenderMonoFrame(int width, int height);
    public static native void nativePlayAnim(int animIdx);
    public static native void nativeStepAnim(int delta);
    public static native void nativeToggleAutoCycle();
    public static native void nativeSetCharacterForm(int formId);
    public static native void nativeSetExpressionOverride(int exprPreset);
    public static native void nativeTriggerUiAction(int actionId);
    public static native void nativeAdjustScale(float ratio);
    public static native void nativeSetHandVisMode(int mode);
    public static native void nativeSetHandTrackingEnabled(boolean enabled);
    public static native boolean nativeIsHandTrackingEnabled();
    public static native int nativeGetTrackedHandCount();
    public static native boolean nativeIsPerceptionActive();
    public static native void nativeOnSensorQuaternion(float qx, float qy, float qz, float qw);
    public static native void nativeOnTouchpad(int action, float normX, float normY, float dx, float dy);
    public static native int nativePollPendingEvent();
    public static native int nativeGetCurrentAnim();
    public static native int nativeGetCurrentForm();
    public static native boolean nativeIsAutoCycle();
    public static native boolean nativeIsSpatialPetMode();
    public static native boolean nativeIsBattleActive();
    public static native int nativeGetBattlePhase();
    public static native int nativeGetBattleQueuedMove();
    public static native void nativeQueueVoiceBattleMove(int moveId);
    public static native void nativeUseBattleMove(int moveId);
    public static native void nativeSetBattleSpecies(int side, int speciesId);
    public static native int nativeGetBattleSpecies(int side);
    public static native int nativeGetBattleMoveId(int slotIdx);
    public static native String nativeGetStatusText();
    public static native void nativeSetPreferNoElectrochromic(boolean preferNoEc);
    public static native boolean nativeIsPreferNoElectrochromic();
    public static native void nativeOnGlassForegroundChanged(boolean inForeground);
    public static native void nativeStopSession();
    public static native void nativeSetExternalGlassesConnected(boolean connected);
    public static native void nativeSetDisplayRenderMode(int mode);
    public static native void nativeSetMirrorGlassMode(boolean enabled);
    public static native void nativeSetGamepadInput(float lx, float lz, float rx, float ry);
    public static native String nativeGetDiagnosticSummary();

    public static final String[] BATTLE_SPECIES_LABELS = new String[]{
        "⚡皮卡丘", "🔥喷火龙", "🌊水箭龟", "🍃妙蛙花", "🔮超梦"
    };

    public static final String[] BATTLE_MOVE_SHORT_LABELS = new String[]{
        "⚡十万伏特", "🔥大字爆炎", "🌊高压水炮", "🍃飞叶风暴", "☄️流星群", "🔮精神强念",
        "💨电光一闪", "🗡️铁尾",     "🔥喷射火焰", "🐉龙之爪",   "❄️冰冻光束", "🧪污泥炸弹", "💥伏特攻击"
    };

    public static final String[] BATTLE_MOVE_STROKE_HEX = new String[]{
        "#FFE042", "#FF6B2B", "#38D8FF", "#42FA88", "#C45CFF", "#FF58D8",
        "#8CF0FF", "#D8E4F8", "#FF8832", "#36F8B0", "#74F2FF", "#CA58FF", "#FFD028"
    };

    // ========================================================================
    // 24 Interactive Skeletal Actions Metadata (Shared across Glasses & Phone)
    // ========================================================================
    public static final String[] SHORT_ACTION_LABELS = new String[]{
        "01 待机呼吸", "02 挥手招呼", "03 欢呼连跳", "04 摸头撒娇",
        "05 戳肚大笑", "06 十万伏特", "07 铁尾劈击", "08 高压电球",
        "09 电光一闪", "10 伏特冲锋", "11 捧吃树果", "12 瞌睡蜷眠",
        "13 惊醒抖毛", "14 歪头好奇", "15 卖萌比耶", "16 四足小跑",
        "17 双足散步", "18 开心热舞", "19 后空翻秀", "20 生气跺脚",
        "21 委屈垂耳", "22 晕眩转星", "23 摇尾讨好", "24 精灵球秀"
    };

    public static final String[][] ACTION_CARDS = new String[][]{
        {"[01/24] 灵动待机呼吸 · Idle Alive", "全身呼吸起伏 + 6DoF眼神追随 + 耳尾弹簧物理", "直接伸手穿过皮卡丘：摸头顶、戳红脸颊、拨长耳朵、挠肚皮、摸尾巴均可实时触发反应！"},
        {"[02/24] 开心挥手打招呼 · Wave Hello", "右爪高举摆动 + 歪头微笑 + 欢快摇尾", "隔空左右挥手（👋）或点击此动作，皮卡丘会热情举爪向你打招呼 Pika~！"},
        {"[03/24] 欢呼原地连跳 · Happy Jump", "蓄力屈膝起跳 + 空中双耳后掠 + 落地弹性缓冲", "测试后肢大腿/小腿/脚趾三段骨骼屈伸与落地时双耳弹簧惯性下垂回弹！"},
        {"[04/24] 摸头享受撒娇 · Head Pet Bliss", "眯眼弯弯(^_^) + 仰头蹭手掌 + 红晕脸颊冒爱心", "将真手伸到皮卡丘头顶轻轻抚摸，头部骨骼实时朝你掌心偏转依偎！"},
        {"[05/24] 戳肚皮哈哈大笑 · Belly Tickle", "仰身张嘴大笑(:DDD) + 双爪拍肚 + 双脚乱蹬", "用手指伸向皮卡丘圆滚滚的小肚皮轻戳，即可随时触发痒痒大笑反馈！"},
        {"[06/24] 十万伏特大招 · Thunderbolt!", "蓄力伏低 + 电气囊白炽闪光 + 跃起雷霆万钧", "张开手掌（🖐）亦可直接释放十万伏特！3D分叉闪电链与环形电浪全空间绽放！"},
        {"[07/24] 铁尾回旋劈击 · Iron Tail!", "闪电尾泛起金属银辉 + 空中360°前空翻甩尾重劈", "重点测试48骨骼全身腾空翻转与3节尾巴骨骼高速挥砍轨迹！"},
        {"[08/24] 电球蓄力发射 · Electro Ball", "双爪与尾尖汇聚等离子电球 + 转身抛射弹跳电球", "握拳手势（✊）亦可直接召唤蓄力电球！观察电球在3D空间的真实立体深度！"},
        {"[09/24] 电光一闪冲刺 · Quick Attack", "四肢压低俯冲姿态 + 8字形高速折返残影冲刺", "测试Waist根骨骼大范围空间位移与急停转身时的脊柱倾角动力学！"},
        {"[10/24] 伏特攻击冲锋 · Volt Tackle", "全身包裹金色高压电盾 + 迎风背耳无畏冲锋", "皮卡丘化作金色雷霆护盾向前突进，双耳随风压向后贴伏！"},
        {"[11/24] 投喂捧吃树果 · Eat Oran Berry", "抛投3D蓝橘树果 + 双爪捧果凑嘴咀嚼4口 + 欢呼", "伸出食指轻弹（☝️）也能随时抛投树果！双臂骨骼精准合拢把树果捧在嘴边！"},
        {"[12/24] 打瞌睡点头蜷眠 · Sleepy Nap", "半眯眼连点两次头 + 趴地蜷缩熟睡 + 漂浮Zzz气泡", "观察眼部UV从半眯(Row1)平滑切换到闭眼安睡(Row2)与缓慢深呼吸起伏！"},
        {"[13/24] 惊醒激灵抖毛 · Startled Shake", "张嘴惊醒(O)小跳 + 从头耳到尾巴高频波浪抖毛", "测试头→胸→腰→尾相位差传播的全身高频抖动骨骼链解算！"},
        {"[14/24] 歪头好奇嗅探 · Curious Tilt", "凑近左歪头28°→右歪头28° + 单耳竖起微动嗅探", "还原宝可梦经典歪头杀！左右耳非对称独立控制，灵动感拉满！"},
        {"[15/24] 卖萌比耶眨眼 · Cute V-Pose", "单脚俏皮翘起 + 右爪举至脸颊旁 + 弯眼甜笑星光", "对着眼镜比出V字剪刀手（✌️）即可触发同款卖萌合拍动作！"},
        {"[16/24] 四足欢快小跑 · Quadruped Run", "完全切换非人形四足着地步态 + 前后肢交替奔跑", "重点验证非人形四足生物步态：躯干前倾水平，双爪与后腿真实四足交替奔跑！"},
        {"[17/24] 双足俏皮散步 · Bipedal Waddle", "左右摇摆企鹅式萌步 + 双臂反向摆动 + 尾巴平衡", "测试左右大腿/小腿/脚掌标准行走周期与骨盆左右重心摆动！"},
        {"[18/24] 开心律动热舞 · Happy Groove", "左右扭胯律动 + 双爪交替上举打节拍 + 8字摇尾", "极具节奏感的全身协调舞蹈，方便全方位观察蒙皮权重平滑度！"},
        {"[19/24] 360°后空翻特技 · Backflip", "深蹲蓄力 + 抱膝腾空360°后空翻 + 稳健落地亮相", "全方位展示立体SBS视差下的空中翻转与落地缓冲！"},
        {"[20/24] 生气鼓脸跺脚 · Angry Stomp", "怒目挑眉(\\o o/) + 撇嘴(^) + 脸颊冒电左右跺脚", "测试愤怒表情UV切片与高频左右脚交替跺地动作！"},
        {"[21/24] 委屈垂耳低头 · Sad Droop", "双耳彻底垂落贴肩 + 低头八字眉(/o o\\) + 对手指", "双爪在胸前委屈相碰对戳，长耳朵大幅度下垂，伸手摸头即可哄开心！"},
        {"[22/24] 受击晕眩转星 · Dizzy Stars", "紧闭双眼(>_<)摇晃脑袋 + 头顶3D金星环绕旋转", "头部与上身呈圆周摇晃轨迹，头顶骨骼锚点实时悬浮3颗旋转金星！"},
        {"[23/24] 摇尾讨好求摸 · Tail Wag Beg", "乖巧端坐前倾仰视 + 双爪端胸前 + 闪电尾高速摇摆", "尾巴3节骨骼呈正弦波高速摆动，等待你伸手摸头或投喂树果！"},
        {"[24/24] 精灵球登场演出 · PokéBall Show", "3D红白精灵球晃动弹开 + 白金光束化形登场欢呼", "完整重现宝可梦从3D精灵球中化光跃出并落地的经典演出！"}
    };

    private static final String[] SPATIAL_BUTTON_LABELS = new String[]{
        "◀ 上一动作",
        "下一动作 ▶",
        "🔄 自动轮播",
        "🏠空间/🎯眼前",
        "⚡ 十万伏特",
        "🍓 喂食物",
        "🤲 唤上掌心",
        "🎾 丢球捡回",
        "♂/♀ 切换尾巴",
        "✨ 闪光异色",
        "🐉 非人形兽",
        "🚪 返回AR",
        "⚔️ 宝可梦对战"
    };

    private static final String[] GESTURE_BANNERS = new String[]{
        "🏠 空间伙伴在线 · 🤲掌心朝上上掌心 / ▼顶部小三角展开【🍓喂食物 · ⚔️宝可梦对战 · 🎾丢球】！",
        "💕 正在摸头抚摸 · 皮卡丘随机仰头蹭掌 / 飞机耳依偎 / 小脚欢快蹬地 Pika-Pika！",
        "⚡ 触碰红脸颊电气囊 · 噼啪金色电火花实时跳跃指尖！",
        "🐰 拨弄长耳朵 · 3节耳骨实时弹簧阻尼物理弯曲回弹！",
        "⚡ 轻抚背后闪电尾 · 真实Z深度遮挡 + 俯身防穿模尾巴欢快摇摆！",
        "😆 戳中软萌小肚皮 · 皮卡丘仰身哈哈大笑拍肚皮！",
        "🖐 前推张掌触发 · 【十万伏特 100,000V】全身雷霆绽放！",
        "✊ 握拳手势触发 · 【高压电球】正在双爪与尾尖蓄力汇聚！",
        "✌️ V字剪刀手触发 · 【皮卡丘卖萌比耶】甜笑眨眼跳！",
        "🍓 美味投喂 · 3D果子抛物线飞出，皮卡丘双爪捧果大口开吃！",
        "🍓 指尖美食就绪 · 递到皮卡丘嘴边亲手喂它吧！",
        "🎯 已切换【眼前测试台模式】 · 皮卡丘固定在眼前62cm方便逐一测动作！",
        "🤏 靠近身体捏合抓移 / 🤏🤏 双手捏合无级缩放大小与360°旋转！",
        "👋 隔空挥手识别 · 皮卡丘高举右爪向你热情打招呼 Pika~！",
        "🔄 24动作自动轮播测试中 · 每6.2秒自动演示下一个动作！",
        "🐉 已切换【0骨骼静态网格→自动生成37骨骼+蒙皮】非人形幻灵兽！",
        "🔴 3D精灵球抛物线落地弹跳召唤！顺着球往下看地面上的皮卡丘吧！",
        "🤲 掌心独占锁定成功 · 另一只手掌心向上稳放旁边，有概率凑过来贴手心撒娇！",
        "🛋️ 已识别真实台面(桌子/椅子/床) · 皮卡丘已记住位置并跳上来巡游！",
        "🦘 空间跨台跳跃 · 皮卡丘正在地面、椅子、床与书桌之间自由跳跃！",
        "🥰 小脸贴在手心里 · 皮卡丘把脸颊靠进你的掌心软糯蹭蹭~ Pika-Pika！",
        "☝️ 手指挑逗互动 · 皮卡丘猫爪轻拍追逐手指 / 凑近嗅指尖 / 双爪抱手指！",
        "✋ 开心击掌 High-Five · 皮卡丘踮起脚尖举起小肉垫拍向你的手心！",
        "🥰 托下巴挠痒痒 · 皮卡丘舒服得仰起小脑袋眯眼蹬腿享受！",
        "😴 掌心暖洋洋打瞌睡 · 皮卡丘伸懒腰打哈欠，蜷在你的手心里小憩 Zzz...",
        "🐾 四足爬到掌心边缘 · 皮卡丘四肢着地爬到指尖边，低头往下好奇张望！",
        "👉 指引你看前方！ · 皮卡丘转过身伸爪指向前面，回头催你快看前方！",
        "🧼 爱干净整理毛发 · 皮卡丘正用小爪子洗脸、拉下长耳朵顺毛、理闪电尾！",
        "💪 单指抵胸比力气中！ · 皮卡丘扎稳马步双爪用力顶推你的手指！Piii-ka！",
        "🏆 比力气皮卡丘赢啦！ · 你让了它一下，皮卡丘得意挺胸欢呼跳跃！",
        "🍓 美食已放到指尖！ · 递到皮卡丘嘴边亲手喂它，或轻挥手抛给它！",
        "😋 啊呜一口吃掉啦！ · 亲手喂进嘴里的果子好甜好香呀~ Pika-Pika 💕",
        "🎾 丢球出发啦！ · 皮卡丘四足飞奔去把玩具球捡回来！",
        "🎾 捡回来啦！ · 皮卡丘把球欢快抱回你面前献宝啦~ Pika-Pika！",
        "🐿️ 松鼠式四足趴伏爬行 · 皮卡丘四肢着地翘尾张望、走走停停小碎步爬行嗅探！",
        "🥰 贴近你的手心撒娇 · 皮卡丘凑过来把小脸贴进手心蹭蹭~（手不稳或拿开即停）",
        "⚔️ 宝可梦空间对战开启！裸手点击技能卡/换宠 或 直接语音喊出招式！",
        "⚡ 旗舰奥义【十万伏特】！三维分叉雷霆主干 + 锯齿电流激波轰击！",
        "💨 先制突袭【电光一闪】！Z字白金残影极速冲撞对手！",
        "🗡️ 钢系重击【铁尾】！金属铬银光泽 360° 空翻重劈！",
        "🌐 高压电浆球激射而出，正面轰击对手！",
        "💥 语音奥义【伏特攻击】！全身包裹黄金雷盾无畏猛撞！",
        "🔥 炽热吐息【喷射火焰】！高温烈焰洪流席卷战场！",
        "🔥 旗舰奥义【大字爆炎】！五柱立体「大」字火墙旋转拍击烙印！",
        "🐉 龙系利爪【龙之爪】！翠绿龙焰双爪凌空撕裂！",
        "🌪️ 苍白风刃破空斩击！",
        "🏆 对战胜利！慢镜头击倒达成！点击【再战一场】解锁异色宝可梦！",
        "😵 我方宝可梦体力耗尽… 点击【再战一场】或喊「再来一局」满血重战！",
        "🤔 默契歪头模仿 · 你歪头看皮卡丘，它也好奇歪着小脑袋学你~ Pi…ka？",
        "☝️ 已锁定你的指挥指尖！现在手指绕一圈，指挥皮卡丘【360°后空翻】！",
        "🤸 训犬指令达成！指尖绕圈指挥 → 皮卡丘漂亮完成【360°后空翻】！",
        "🐾 乖巧握手 / 换手！皮卡丘端正坐好把小肉垫搭进你手心里啦~ Pika-pi！",
        "🐶 训犬手势【坐下！】 · 皮卡丘收腿端正坐好，竖耳摇尾乖乖等指令！",
        "🐶 训犬手势【趴下！】 · 皮卡丘顺从四肢贴地趴好（再压手一次可指挥打滚！）",
        "🔄 训犬连招【打滚！】 · 皮卡丘在地上开心 360° 翻滚一圈起身欢呼！",
        "🐾 训犬手势【过来！】 · 皮卡丘四足飞奔跑到你面前乖巧坐好啦！",
        "⚡ 已切换【皮卡丘】登场参战！电系极速先攻 · 十万伏特就绪！",
        "🔥 已切换【喷火龙】振翅降临！火/飞行系 · 大字爆炎与流星群就绪！",
        "🌊 已切换【水箭龟】重装上阵！水系重炮 · 高压水炮与冰冻光束就绪！",
        "🍃 已切换【妙蛙花】觉醒登场！草/毒系 · 140叶飞叶风暴与污泥炸弹就绪！",
        "🔮 已切换【传说宝可梦·超梦】降临！超能系 · 精神强念全属性制霸！",
        "❄️🧪 元素特攻命中！寒霜冰冻光束 / 剧毒污泥炸弹席卷目标！",
        "❄️ 身体被 3D 多面体寒冰结晶彻底冻结，本回合无法动弹！",
        "⚡ 全身麻痹电弧乱窜，身体发麻无法使出招式！",
        "🌊 旗舰奥义【高压水炮】！菲涅尔折射水芯 + 双螺旋泡沫水柱轰击！",
        "🍃 旗舰奥义【飞叶风暴】！140 片发光叶脉利刃龙卷风席卷全场！",
        "☄️ 旗舰奥义【流星群】！暗紫空间裂隙洞开 · 八连龙焰陨石饱和轰炸！",
        "🔮 旗舰奥义【精神强念】！目标失重悬浮 · 三轴全息力场环坍缩重砸！"
    };

    private static final String[] WRIST_LABELS = new String[]{
        "🤲上掌心",
        "🍓喂食物",
        "🎾丢球玩",
        "🏠/🎯模式"
    };

    private static final String[] MODEL_ASSET_FILES = new String[]{
        "models/pikachu_m.pkmr",      // 0: Male Pikachu (48 bones)
        "models/pikachu_f.pkmr",      // 1: Female Heart-Tail Pikachu (48 bones)
        "models/spirit_beast.pkmr",   // 2: Auto-Rigged Non-Humanoid Creature (37 bones)
        "models/charizard.pkmr",      // 3: Legacy Charizard Fallback
        "models/btl_charizard.pkmr",  // 4: Official 3DS Charizard (63 bones + 7 PKMA clips)
        "models/btl_blastoise.pkmr",  // 5: Official 3DS Blastoise (44 bones + 7 PKMA clips)
        "models/btl_venusaur.pkmr",   // 6: Official 3DS Venusaur  (58 bones + 7 PKMA clips)
        "models/btl_mewtwo.pkmr"      // 7: Official 3DS Mewtwo    (55 bones + 7 PKMA clips)
    };

    private static final String[] CHAR_TEX_FILES = new String[]{
        "textures/pika_body.png",            // 0
        "textures/pika_cheek.png",           // 1
        "textures/pika_mouth.png",           // 2
        "textures/pika_eye.png",             // 3
        "textures/pika_body_nor.png",        // 4
        "textures/shiny_body.png",           // 5
        "textures/shiny_cheek.png",          // 6
        "textures/shiny_mouth.png",          // 7
        "textures/shiny_eye.png",            // 8
        "textures/spirit_body.png",          // 9
        "textures/charizard_body_a.png",     // 10
        "textures/charizard_body_b.png",     // 11
        "textures/charizard_eye.png",        // 12
        "textures/charizard_shiny_a.png",    // 13
        "textures/charizard_shiny_b.png",    // 14
        "textures/charizard_shiny_eye.png",  // 15
        "textures/btl_charizard.png",        // 16: Official 3DS 1024x1024 Charizard Atlas
        "textures/btl_charizard_shiny.png",  // 17: Official 3DS Shiny Black Charizard Atlas
        "textures/btl_blastoise.png",        // 18: Official 3DS 1024x1024 Blastoise Atlas
        "textures/btl_blastoise_shiny.png",  // 19: Official 3DS Shiny Blastoise Atlas
        "textures/btl_venusaur.png",         // 20: Official 3DS 1024x1024 Venusaur Cutout Atlas
        "textures/btl_venusaur_shiny.png",   // 21: Official 3DS Shiny Golden Venusaur Atlas
        "textures/btl_mewtwo.png",           // 22: Official 3DS 1024x1024 Mewtwo Atlas
        "textures/btl_mewtwo_shiny.png"      // 23: Official 3DS Shiny Emerald Mewtwo Atlas
    };

    private static byte[] readAssetBytes(Context ctx, String assetPath) throws Exception {
        try (InputStream is = ctx.getAssets().open(assetPath);
             ByteArrayOutputStream bos = new ByteArrayOutputStream(65536)) {
            byte[] buf = new byte[16384];
            int n;
            while ((n = is.read(buf)) > 0) {
                bos.write(buf, 0, n);
            }
            return bos.toByteArray();
        }
    }

    public static void loadFeelConfigFromAssetsOrOverride(Context ctx) {
        if (!sLoaded || ctx == null) return;
        // 1. Load packaged baseline feel config from assets/pika_feel_config.ini
        try {
            byte[] assetBytes = readAssetBytes(ctx, "pika_feel_config.ini");
            if (assetBytes != null && assetBytes.length > 0) {
                nativeLoadFeelConfig(new String(assetBytes, StandardCharsets.UTF_8));
            }
        } catch (Throwable t) {
            Log.w(TAG, "Default pika_feel_config.ini notice: " + t.getMessage());
        }
        // 2. Optional zero-rebuild hot-override from /sdcard/Android/data/com.xreal.pikachuxr/files/pika_feel_config.ini
        try {
            File extDir = ctx.getExternalFilesDir(null);
            if (extDir != null) {
                File overrideFile = new File(extDir, "pika_feel_config.ini");
                if (overrideFile.isFile() && overrideFile.length() > 0 && overrideFile.length() < 262144) {
                    try (FileInputStream fis = new FileInputStream(overrideFile);
                         ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                        byte[] buf = new byte[8192];
                        int n;
                        while ((n = fis.read(buf)) > 0) bos.write(buf, 0, n);
                        nativeLoadFeelConfig(new String(bos.toByteArray(), StandardCharsets.UTF_8));
                        Log.i(TAG, "Applied external hot-override pika_feel_config.ini: " + overrideFile.getAbsolutePath());
                    }
                }
            }
        } catch (Throwable ignored) {
        }
    }

    @SuppressWarnings("deprecation")
    private static void uploadSingleTextureAssetSafe(Context ctx, int category, int index, String assetPath) {
        final int TILE_MAX = 4096;
        try {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            try (InputStream bis = ctx.getAssets().open(assetPath)) {
                BitmapFactory.decodeStream(bis, null, bounds);
            }
            int fullW = bounds.outWidth;
            int fullH = bounds.outHeight;
            if (fullW <= 0 || fullH <= 0) return;

            // >4K Chunked Streaming Path: prevents Android Canvas/Bitmap >100MB OOM & GL driver stalls!
            if (fullW > TILE_MAX || fullH > TILE_MAX) {
                if (nativeAllocEmptyTexture2D(category, index, fullW, fullH)) {
                    try (InputStream ris = ctx.getAssets().open(assetPath)) {
                        BitmapRegionDecoder brd = BitmapRegionDecoder.newInstance(ris, false);
                        if (brd != null) {
                            try {
                                BitmapFactory.Options tileOpts = new BitmapFactory.Options();
                                tileOpts.inScaled = false;
                                tileOpts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                                Rect rect = new Rect();
                                for (int y = 0; y < fullH; y += TILE_MAX) {
                                    int th = Math.min(TILE_MAX, fullH - y);
                                    for (int x = 0; x < fullW; x += TILE_MAX) {
                                        int tw = Math.min(TILE_MAX, fullW - x);
                                        rect.set(x, y, x + tw, y + th);
                                        Bitmap tile = brd.decodeRegion(rect, tileOpts);
                                        if (tile != null) {
                                            if (tile.getConfig() != Bitmap.Config.ARGB_8888) {
                                                Bitmap conv = tile.copy(Bitmap.Config.ARGB_8888, false);
                                                tile.recycle();
                                                tile = conv;
                                            }
                                            if (tile != null) {
                                                nativeUploadTextureSubImage(category, index, x, y, tile);
                                                tile.recycle();
                                            }
                                        }
                                    }
                                }
                                nativeFinalizeTextureMipmaps(category, index);
                                Log.i(TAG, "Streamed >4K texture [" + assetPath + "] " + fullW + "x" + fullH + " in 4096px tiles");
                                return;
                            } finally {
                                brd.recycle();
                            }
                        }
                    }
                }
            }

            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inScaled = false;
            opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
            int sample = 1;
            while ((fullW / sample) > TILE_MAX || (fullH / sample) > TILE_MAX) {
                sample *= 2;
            }
            opts.inSampleSize = sample;
            try (InputStream is = ctx.getAssets().open(assetPath)) {
                Bitmap bmp = BitmapFactory.decodeStream(is, null, opts);
                if (bmp != null) {
                    if (bmp.getConfig() != Bitmap.Config.ARGB_8888) {
                        Bitmap conv = bmp.copy(Bitmap.Config.ARGB_8888, false);
                        bmp.recycle();
                        bmp = conv;
                    }
                    if (bmp != null) {
                        nativeUploadTexture(category, index, bmp);
                        bmp.recycle();
                    }
                }
            }
        } catch (Throwable err) {
            Log.w(TAG, "Character texture load notice (" + assetPath + "): " + err.getMessage());
        }
    }

    public static void uploadModelsAndTextures(Context ctx) {
        if (!sLoaded) return;
        loadFeelConfigFromAssetsOrOverride(ctx);

        // 1. Upload Skinned PKMR Models (PikachuM, PikachuF, Auto-Rigged Non-Humanoid Beast)
        if (ctx != null) {
            for (int m = 0; m < MODEL_ASSET_FILES.length; m++) {
                try {
                    byte[] bytes = readAssetBytes(ctx, MODEL_ASSET_FILES[m]);
                    nativeUploadModelBytes(m, bytes);
                    Log.i(TAG, "Uploaded PKMR model [" + m + "] " + MODEL_ASSET_FILES[m] + " (" + bytes.length + " bytes)");
                } catch (Throwable t) {
                    Log.e(TAG, "Failed uploading model " + MODEL_ASSET_FILES[m], t);
                }
            }
        }

        // 2. Upload 24 Crisp Action Telemetry Info Cards (category 0)
        // 2. UploadCharacter Skin & Expression Atlas Textures (category 4, with >4K chunked streaming!)
        if (ctx != null) {
            for (int t = 0; t < CHAR_TEX_FILES.length; t++) {
                uploadSingleTextureAssetSafe(ctx, 4, t, CHAR_TEX_FILES[t]);
            }
        }

        // 3. Upload 2 Top Crystal Triangle Toggle Gems (category 5: 0 = ▼, 1 = ▲)
        for (int t = 0; t < 2; t++) {
            Bitmap tbmp = createToggleTriBitmap(t == 1);
            nativeUploadTexture(5, t, tbmp);
            tbmp.recycle();
        }

        // 4. Upload All Localized 3D Spatial UI Cards, Buttons, Wrist Pills, Banners & 53 Battle Cards!
        sPendingUiTexReload = false;
        uploadUiTexturesForLang(ctx);
    }

    private static volatile boolean sPendingUiTexReload = false;

    public static void requestReloadUiTextures() {
        sPendingUiTexReload = true;
    }

    public static void pollAndReloadUiTexturesIfNeeded(Context ctx) {
        if (!sPendingUiTexReload || !sLoaded) return;
        sPendingUiTexReload = false;
        uploadUiTexturesForLang(ctx);
    }

    public static void uploadUiTexturesForLang(Context ctx) {
        if (!sLoaded) return;
        int lang = PikaI18n.getLang(ctx);

        // Category 0: 24 Action Telemetry Info Cards
        String[][] cards = PikaI18n.getActionCards(lang);
        for (int i = 0; i < cards.length; i++) {
            Bitmap bmp = createInfoCardBitmap(cards[i][0], cards[i][1], cards[i][2]);
            nativeUploadTexture(0, i, bmp);
            bmp.recycle();
        }

        // Category 1: 13 Top Spatial Control Buttons
        String[] spBtns = PikaI18n.getSpatialButtonLabels(lang);
        for (int b = 0; b < spBtns.length; b++) {
            Bitmap bmp = createButtonBitmap(spBtns[b], b);
            nativeUploadTexture(1, b, bmp);
            bmp.recycle();
        }

        // Category 2: 68 Live Touch & Bare-Hand Gesture Banners
        String[] banners = PikaI18n.getGestureBanners(lang, GESTURE_BANNERS);
        for (int g = 0; g < banners.length; g++) {
            Bitmap bmp = createGestureBannerBitmap(banners[g], g);
            nativeUploadTexture(2, g, bmp);
            bmp.recycle();
        }

        // Category 3: 4 Left-Palm Wrist Menu Pills
        String[] wrists = PikaI18n.getWristLabels(lang);
        for (int w = 0; w < wrists.length; w++) {
            Bitmap bmp = createWristMenuBitmap(wrists[w], w);
            nativeUploadTexture(3, w, bmp);
            bmp.recycle();
        }

        // Category 6: 53 Pokémon Battle 3D Move Cards, Switcher Pills, Nameplates, Status Badges & Voice Queue Pills
        String[] mvShort = PikaI18n.getBattleMoveShortLabels(lang);
        String[] mvSubs  = PikaI18n.getBattleMoveSubDescs(lang);
        String[] moveBgHex = new String[]{
            "#3A2B08", "#3A1408", "#08283C", "#0C321C", "#240E3A", "#340E30",
            "#0E2A38", "#202636", "#361808", "#0C3026", "#0C2C3A", "#2A1038", "#3B2606"
        };
        for (int bc = 0; bc < 13; bc++) {
            Bitmap bbmp = createBattleMoveCardBitmap(mvShort[bc], mvSubs[bc],
                    BATTLE_MOVE_STROKE_HEX[bc], moveBgHex[bc]);
            nativeUploadTexture(6, bc, bbmp);
            bbmp.recycle();
        }
        String[] remTxt = PikaI18n.rematchCardText(lang);
        Bitmap remBmp = createBattleMoveCardBitmap(remTxt[0], remTxt[1], "#52FA9E", "#103322");
        nativeUploadTexture(6, 13, remBmp);
        remBmp.recycle();

        String[] exTxt = PikaI18n.exitBattleCardText(lang);
        Bitmap exBmp = createBattleMoveCardBitmap(exTxt[0], exTxt[1], "#FF8FA8", "#321420");
        nativeUploadTexture(6, 14, exBmp);
        exBmp.recycle();

        String[] specStroke = {"#FFE047", "#FF7838", "#42D4FF", "#48F58E", "#E068FF"};
        String[] specBg     = {"#2A200A", "#2E150A", "#0C2438", "#0E2E1C", "#281238"};
        for (int sp = 0; sp < 5; sp++) {
            Bitmap pBmp = createBattleNameplateBitmap(PikaI18n.switcherPillText(lang, false, sp), specStroke[sp], specBg[sp]);
            nativeUploadTexture(6, 15 + sp, pBmp);
            pBmp.recycle();

            Bitmap eBmp = createBattleNameplateBitmap(PikaI18n.switcherPillText(lang, true, sp), specStroke[sp], specBg[sp]);
            nativeUploadTexture(6, 20 + sp, eBmp);
            eBmp.recycle();
        }

        String[] shinyStroke = {"#FFB838", "#FF5268", "#B66CFF", "#FFE24A", "#58FFA0"};
        String[] shinyBg     = {"#2C1E0A", "#1E1428", "#221234", "#2A240C", "#102E20"};
        for (int sp = 0; sp < 5; sp++) {
            Bitmap nBmp = createBattleNameplateBitmap(PikaI18n.nameplateText(lang, false, sp), specStroke[sp], specBg[sp]);
            nativeUploadTexture(6, 25 + sp, nBmp);
            nBmp.recycle();

            Bitmap sBmp = createBattleNameplateBitmap(PikaI18n.nameplateText(lang, true, sp), shinyStroke[sp], shinyBg[sp]);
            nativeUploadTexture(6, 30 + sp, sBmp);
            sBmp.recycle();
        }

        String[] stBadges = PikaI18n.statusBadgeLabels(lang);
        String[] stStroke = {"#FF6828", "#5CE8FF", "#FFE038", "#D44CFF"};
        String[] stBg     = {"#3A1208", "#0A2A38", "#362A08", "#2C0E3A"};
        for (int sb = 0; sb < 4; sb++) {
            Bitmap bBmp = createBattleNameplateBitmap(stBadges[sb], stStroke[sb], stBg[sb]);
            nativeUploadTexture(6, 35 + sb, bBmp);
            bBmp.recycle();
        }

        Bitmap idleVoiceBmp = createGestureBannerBitmap(PikaI18n.idleVoiceBannerText(lang), 0);
        nativeUploadTexture(6, 39, idleVoiceBmp);
        idleVoiceBmp.recycle();

        for (int m = 0; m < 13; m++) {
            Bitmap vbmp = createGestureBannerBitmap(PikaI18n.queuedVoiceBannerText(lang, mvShort[m]), 2);
            nativeUploadTexture(6, 40 + m, vbmp);
            vbmp.recycle();
        }
    }

    private static Bitmap createBattleMoveCardBitmap(String title, String sub, String strokeHex, String bgHex) {
        final int w = 640, h = 192;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(8, 8, w - 8, h - 8);
        int bgCol = Color.parseColor(bgHex);
        p.setShader(new LinearGradient(0, 0, w, h,
                Color.argb(238, Color.red(bgCol), Color.green(bgCol), Color.blue(bgCol)),
                Color.argb(238, 16, 14, 24),
                Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, 46, 46, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(6.0f);
        p.setColor(Color.parseColor(strokeHex));
        c.drawRoundRect(rect, 46, 46, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextAlign(Paint.Align.CENTER);
        p.setTextSize(54f);
        float tw = p.measureText(title);
        if (tw > w - 44f && tw > 1f) {
            p.setTextSize(54f * (w - 44f) / tw);
        }
        p.setColor(Color.WHITE);
        c.drawText(title, w * 0.5f, 88f, p);

        p.setTextSize(32f);
        float sw = p.measureText(sub);
        if (sw > w - 44f && sw > 1f) {
            p.setTextSize(32f * (w - 44f) / sw);
        }
        p.setColor(Color.parseColor(strokeHex));
        c.drawText(sub, w * 0.5f, 146f, p);
        return bmp;
    }

    private static Bitmap createBattleNameplateBitmap(String text, String strokeHex, String bgHex) {
        final int w = 640, h = 116;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(8, 8, w - 8, h - 8);
        int bg = Color.parseColor(bgHex);
        p.setColor(Color.argb(228, Color.red(bg), Color.green(bg), Color.blue(bg)));
        c.drawRoundRect(rect, 50, 50, p);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(5.0f);
        p.setColor(Color.parseColor(strokeHex));
        c.drawRoundRect(rect, 50, 50, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(46f);
        float nw = p.measureText(text);
        if (nw > w - 44f && nw > 1f) {
            p.setTextSize(46f * (w - 44f) / nw);
        }
        p.setTextAlign(Paint.Align.CENTER);
        p.setColor(Color.WHITE);
        Paint.FontMetrics fm = p.getFontMetrics();
        float cy = h * 0.5f - (fm.ascent + fm.descent) * 0.5f;
        c.drawText(text, w * 0.5f, cy, p);
        return bmp;
    }

    private static Bitmap createToggleTriBitmap(boolean expanded) {
        final int sz = 256;
        Bitmap bmp = Bitmap.createBitmap(sz, sz, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        float cx = sz * 0.5f;
        float cy = sz * 0.5f;

        p.setShader(new RadialGradient(cx, cy, sz * 0.44f,
                new int[]{Color.argb(155, 255, 228, 120), Color.argb(52, 48, 34, 14), Color.argb(0, 0, 0, 0)},
                new float[]{0.0f, 0.62f, 1.0f},
                Shader.TileMode.CLAMP));
        c.drawCircle(cx, cy, sz * 0.44f, p);
        p.setShader(null);

        Path tri = new Path();
        if (!expanded) {
            tri.moveTo(cx - 66f, cy - 42f);
            tri.lineTo(cx + 66f, cy - 42f);
            tri.lineTo(cx,       cy + 58f);
            tri.close();
        } else {
            tri.moveTo(cx,       cy - 58f);
            tri.lineTo(cx + 66f, cy + 42f);
            tri.lineTo(cx - 66f, cy + 42f);
            tri.close();
        }

        p.setStyle(Paint.Style.FILL);
        p.setShader(new LinearGradient(cx, cy - 58f, cx, cy + 58f,
                Color.argb(242, 255, 238, 130),
                Color.argb(232, 232, 168, 48),
                Shader.TileMode.CLAMP));
        c.drawPath(tri, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeJoin(Paint.Join.ROUND);
        p.setStrokeWidth(6.5f);
        p.setColor(Color.argb(250, 255, 252, 224));
        c.drawPath(tri, p);
        return bmp;
    }

    private static Bitmap createInfoCardBitmap(String title, String meta, String desc) {
        final int w = 1152, h = 336;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(10, 10, w - 10, h - 10);
        p.setShader(new LinearGradient(0, 0, w, h,
                Color.argb(226, 26, 20, 12),
                Color.argb(226, 14, 12, 16),
                Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, 44, 44, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(5.2f);
        p.setColor(Color.argb(215, 255, 218, 96));
        c.drawRoundRect(rect, 44, 44, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(54f);
        float t1 = p.measureText(title);
        if (t1 > w - 88f && t1 > 1f) p.setTextSize(54f * (w - 88f) / t1);
        p.setColor(Color.rgb(255, 244, 178));
        c.drawText(title, 44f, 96f, p);

        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(37f);
        float t2 = p.measureText(meta);
        if (t2 > w - 88f && t2 > 1f) p.setTextSize(37f * (w - 88f) / t2);
        p.setColor(Color.rgb(255, 198, 92));
        c.drawText(meta, 44f, 178f, p);

        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.NORMAL));
        p.setTextSize(31f);
        float t3 = p.measureText(desc);
        if (t3 > w - 88f && t3 > 1f) p.setTextSize(31f * (w - 88f) / t3);
        p.setColor(Color.rgb(236, 232, 224));
        c.drawText(desc, 44f, 262f, p);
        return bmp;
    }

    private static Bitmap createButtonBitmap(String label, int idx) {
        final int w = 512, h = 224;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(12, 12, w - 12, h - 12);
        int topCol, botCol, strokeCol;
        if (idx == 0 || idx == 1 || idx == 2) { // Prev / Next / Auto-Cycle
            topCol = Color.argb(232, 48, 36, 12);
            botCol = Color.argb(232, 24, 18, 8);
            strokeCol = Color.argb(240, 255, 222, 88);
        } else if (idx == 4) { // Thunderbolt
            topCol = Color.argb(234, 66, 42, 8);
            botCol = Color.argb(234, 34, 20, 6);
            strokeCol = Color.argb(245, 255, 236, 72);
        } else if (idx == 5 || idx == 6 || idx == 7) { // Berry / Pokeball / Dance
            topCol = Color.argb(228, 46, 20, 32);
            botCol = Color.argb(228, 24, 10, 18);
            strokeCol = Color.argb(230, 255, 148, 178);
        } else if (idx == 10) { // Non-Humanoid Auto-Rig Beast
            topCol = Color.argb(234, 16, 44, 58);
            botCol = Color.argb(234, 10, 22, 32);
            strokeCol = Color.argb(240, 96, 236, 255);
        } else if (idx == 11) { // Exit
            topCol = Color.argb(228, 56, 18, 22);
            botCol = Color.argb(228, 28, 10, 12);
            strokeCol = Color.argb(215, 255, 118, 128);
        } else {
            topCol = Color.argb(224, 30, 26, 20);
            botCol = Color.argb(224, 16, 14, 12);
            strokeCol = Color.argb(200, 238, 214, 162);
        }

        p.setShader(new LinearGradient(0, 0, 0, h, topCol, botCol, Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, 56, 56, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(5.8f);
        p.setColor(strokeCol);
        c.drawRoundRect(rect, 56, 56, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(62f);
        float tw = p.measureText(label);
        if (tw > w - 52f && tw > 1f) {
            p.setTextSize(62f * (w - 52f) / tw);
        }
        p.setTextAlign(Paint.Align.CENTER);
        p.setColor(Color.rgb(255, 250, 238));
        Paint.FontMetrics fm = p.getFontMetrics();
        float cy = h * 0.5f - (fm.ascent + fm.descent) * 0.5f;
        c.drawText(label, w * 0.5f, cy, p);
        return bmp;
    }

    private static Bitmap createGestureBannerBitmap(String text, int idx) {
        final int w = 1472, h = 160;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(8, 8, w - 8, h - 8);
        boolean activeSpecial = (idx >= 1);
        p.setShader(new LinearGradient(0, 0, w, 0,
                activeSpecial ? Color.argb(230, 44, 30, 12) : Color.argb(214, 22, 20, 18),
                activeSpecial ? Color.argb(230, 28, 18, 12) : Color.argb(214, 14, 14, 14),
                Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, 76, 76, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(4.8f);
        p.setColor(activeSpecial ? Color.argb(235, 255, 214, 86) : Color.argb(180, 230, 210, 170));
        c.drawRoundRect(rect, 76, 76, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(42f);
        float bw = p.measureText(text);
        if (bw > w - 64f && bw > 1f) {
            p.setTextSize(42f * (w - 64f) / bw);
        }
        p.setTextAlign(Paint.Align.CENTER);
        p.setColor(activeSpecial ? Color.rgb(255, 244, 186) : Color.rgb(244, 238, 228));
        Paint.FontMetrics fm = p.getFontMetrics();
        float cy = h * 0.5f - (fm.ascent + fm.descent) * 0.5f;
        c.drawText(text, w * 0.5f, cy, p);
        return bmp;
    }

    private static Bitmap createWristMenuBitmap(String label, int idx) {
        final int w = 448, h = 192;
        Bitmap bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bmp);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);

        RectF rect = new RectF(10, 10, w - 10, h - 10);
        p.setShader(new LinearGradient(0, 0, w, h,
                Color.argb(232, 34, 26, 14),
                Color.argb(232, 18, 14, 10),
                Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, 64, 64, p);
        p.setShader(null);

        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(5.5f);
        int[] cols = {
                Color.rgb(255, 222, 96),
                Color.rgb(255, 196, 68),
                Color.rgb(255, 142, 168),
                Color.rgb(120, 232, 255)
        };
        p.setColor(cols[idx % cols.length]);
        c.drawRoundRect(rect, 64, 64, p);

        p.setStyle(Paint.Style.FILL);
        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(62f);
        float ww = p.measureText(label);
        if (ww > w - 44f && ww > 1f) {
            p.setTextSize(62f * (w - 44f) / ww);
        }
        p.setTextAlign(Paint.Align.CENTER);
        p.setColor(Color.rgb(255, 250, 238));
        Paint.FontMetrics fm = p.getFontMetrics();
        float cy = h * 0.5f - (fm.ascent + fm.descent) * 0.5f;
        c.drawText(label, w * 0.5f, cy, p);
        return bmp;
    }

    // ========================================================================
    // 19-Clip Authentic Pikachu Emotional Voice Engine (SoundPool <5ms Latency)
    // + Layered 3D Electric Thunderbolt / Spark SFX + Tactile Haptics
    // ========================================================================
    private static final String[] PIKACHU_VOICE_FILES = new String[]{
        "voices/v00_pikapika_bright.wav",   // 0: 欢快元气 Pika-Pika! (待机/四足小跑)
        "voices/v01_pikachu_hello.wav",     // 1: 热情打招呼 Pi-ka-chu~! (挥手招呼/登场)
        "voices/v02_pika_jump.wav",         // 2: 清脆活力起跳 Pika! (连跳/后空翻/跨桌椅跳)
        "voices/v03_pikapi_sweet.wav",      // 3: 温柔撒娇 Pika-pi~ (摸头享受/落稳掌心)
        "voices/v04_pikachu_affection.wav", // 4: 软糯依恋 Pika-chuuu~ (摇尾讨好/摸头)
        "voices/v05_belly_laugh.wav",       // 5: 咯咯痒痒大笑 Pika-hehe-hahaha! (戳肚皮大笑)
        "voices/v06_thunder_roar.wav",      // 6: 高亢放电咆哮 Piii-kaaa!! (十万伏特/伏特冲锋)
        "voices/v07_fierce_mad.wav",        // 7: 奶凶发力怒喝 Piii-ka!! (铁尾/电球/生气跺脚)
        "voices/v08_quick_dash.wav",        // 8: 敏捷干脆冲刺 Pi-ka! (电光一闪)
        "voices/v09_happy_sing.wav",        // 9: 旋律欢唱 Pika-pika~ Pikachu~! (吃树果/热舞)
        "voices/v10_sleepy_nap.wav",        // 10: 困倦轻柔呢喃 Pika... Pika... (瞌睡蜷眠)
        "voices/v11_startled_zap.wav",      // 11: 激灵惊呼 Pika?! Pika! (惊醒抖毛/戳红脸颊)
        "voices/v12_curious_tilt.wav",      // 12: 歪头疑惑 Pi... ka? (歪头好奇1)
        "voices/v13_curious_ask.wav",       // 13: 上扬追问 Pi-ka-chu? (歪头好奇2/识别新台面)
        "voices/v14_cute_vpose.wav",        // 14: 得意比耶亮相 Piii-ka-chu~! (卖萌比耶/精灵球秀)
        "voices/v15_sad_whimper.wav",       // 15: 委屈抽泣 Pika... Pikachu... (委屈垂耳低头)
        "voices/v16_dizzy_spin.wav",        // 16: 晕眩转圈 Piii-ka-piii-kaaa~! (受击晕眩转星)
        "voices/v17_ear_soft.wav",          // 17: 软萌轻呼 Pika~ (拨弄左右长耳朵)
        "voices/v18_tail_cheer.wav"         // 18: 元气应答 Pika-pi! Pika~! (摸尾巴/召唤上手/散步)
    };

    // Exact mastered clip durations (ms) so Pikachu NEVER gets cut off mid-sentence!
    private static final int[] PIKACHU_VOICE_DUR_MS = new int[]{
        1060, 960, 690, 780, 1300, 3120, 1350, 640, 540, 2380,
        1790, 1920, 1150, 1130, 1160, 3390, 2170, 910, 1990
    };

    private static volatile Context sAudioAppCtx;
    private static XrealAudioRouter.UsbDirectSoundPool sVoicePool;
    private static final int[] sVoiceSoundIds = new int[PIKACHU_VOICE_FILES.length];
    private static final boolean[] sVoiceReady = new boolean[PIKACHU_VOICE_FILES.length];
    private static volatile boolean sVoicePoolInitialized = false;
    private static volatile int sActiveVoiceStream = 0;
    private static volatile int sVoiceFlipCounter = 0;
    private static volatile long sLastExplicitVoiceMs = 0L;
    private static volatile long sLastAnyVoiceMs = 0L;
    private static volatile long sVoiceStartMs = 0L;
    private static volatile long sVoiceBusyUntilMs = 0L;
    private static final Random sVoiceRng = new Random();
    private static HandlerThread sAudioWorkerThread;
    private static Handler sAudioWorkerHandler;
    private static Vibrator sCachedVibrator;
    private static AudioAttributes sGameAudioAttrs;
    private static AudioFormat sSynthAudioFormat;
    private static final Map<Integer, short[]> sSynthPcmCache = new HashMap<>();
    private static final ArrayDeque<AudioTrack> sActiveSynthTracks = new ArrayDeque<>();

    private static synchronized Handler getAudioWorkerHandler() {
        if (sAudioWorkerThread == null || !sAudioWorkerThread.isAlive()) {
            sAudioWorkerThread = new HandlerThread("PikaAudioWorker");
            sAudioWorkerThread.start();
            sAudioWorkerHandler = new Handler(sAudioWorkerThread.getLooper());
        }
        return sAudioWorkerHandler;
    }

    public static void prewarmAudioAsync(final Context ctx) {
        if (ctx == null) return;
        final Context appCtx = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;
        getAudioWorkerHandler().post(() -> {
            initVoiceSoundPool(appCtx);
            // Pre-synthesize the 6 Flagship Dual-Layer Skill PCM buffers off-thread for 0ms first-cast latency!
            for (int sfxId = 0; sfxId <= 5; sfxId++) {
                ensureDualLayerSkillPcmCached(sfxId, false);
            }
            ensureDualLayerSkillPcmCached(0, true);
        });
    }

    public static synchronized void initVoiceSoundPool(Context ctx) {
        if (sVoicePoolInitialized || ctx == null) return;
        try {
            Context appCtx = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;
            sAudioAppCtx = appCtx;
            XrealAudioRouter.init(appCtx);
            sVoicePool = new XrealAudioRouter.UsbDirectSoundPool(appCtx, 6);
            sVoicePool.setOnLoadCompleteListener((pool, sampleId, status) -> {
                if (status == 0) {
                    for (int i = 0; i < sVoiceSoundIds.length; i++) {
                        if (sVoiceSoundIds[i] == sampleId) {
                            sVoiceReady[i] = true;
                            break;
                        }
                    }
                }
            });
            int loadedCount = 0;
            for (int i = 0; i < PIKACHU_VOICE_FILES.length; i++) {
                try (AssetFileDescriptor afd = appCtx.getAssets().openFd(PIKACHU_VOICE_FILES[i])) {
                    sVoiceSoundIds[i] = sVoicePool.load(afd, 1);
                    loadedCount++;
                } catch (Throwable e) {
                    Log.w(TAG, "Voice asset load notice (" + PIKACHU_VOICE_FILES[i] + "): " + e.getMessage());
                }
            }
            sVoicePoolInitialized = (loadedCount > 0);
            Log.i(TAG, "Initialized Authentic Pikachu Emotional Voice SoundPool (" + loadedCount + " clips)");
        } catch (Throwable t) {
            Log.w(TAG, "initVoiceSoundPool error: " + t.getMessage());
        }
    }

    private static int selectPikachuVoiceClip(int type, int arg) {
        int roll = sVoiceRng.nextInt(100); // True organic randomization on every interaction!
        if (type == 8) {
            // Autonomous roaming / quadruped run / jump-land / hand-approach signature "Pika-Pika!"
            return 0;
        }
        if (type == 2) {
            // Blissful Head Petting, Cheek-in-Palm Nuzzle, Finger Play & Palm Perch:
            // ~88% uses the iconic 四足小跑 "Pika-Pika!" (v00), ~12% sweet Pika-pi~ / Pika-chuuu~ (v03 / v04)!
            if (roll < 88) return 0;
            return (roll < 95) ? 3 : 4;
        }
        if (type == 3) {
            // Electric Cheek Poke (102) vs Electro Ball (7)
            return (arg == 7) ? 7 : 11;
        }
        if (type == 5) {
            // Oran Berry Toss / Happy Munching
            return (roll < 30) ? 0 : 9;
        }
        if (type == 6) {
            // 100,000V Thunderbolt / Volt Tackle Roar!
            return 6;
        }
        if (type != 1) {
            return -1; // Pure UI Crystal Chime (type 7)
        }

        // Special Touch-Zone, Spatial Pet & Manual Expression Codes (100+)
        switch (arg) {
            case 100: return 0;                                  // Explicit iconic "Pika-Pika!" (v00)
            case 101: return (roll < 88) ? 0 : 3;                // Head Petting: 88% 四足小跑 "Pika-Pika!", 12% Pika-pi~
            case 102: return 11;                                 // Red Cheek Poke: Pika?! Pika!
            case 103: return (roll < 75) ? 0 : 17;               // Ear Brush: 75% Pika-Pika!, 25% soft Pika~
            case 104: return (roll < 75) ? 0 : 18;               // Tail Touch: 75% Pika-Pika!, 25% Pika-pi!
            case 105: return 5;                                  // Belly Tickle: Pika-hehe-hahaha!
            case 106: return (roll < 80) ? 0 : 18;               // Summoned to Palm: 80% Pika-Pika!!
            case 107: return (roll < 78) ? 0 : 2;                // Cross-Furniture Jump: 78% Pika-Pika!!
            case 108: return (roll < 55) ? 0 : 13;               // Discovered Real Desk/Chair/Bed: Pika-Pika! / Pi-ka-chu?
            case 109: return (roll < 78) ? 7 : 0;                // Finger Sumo Effort ("比力气使劲推"): Cute-fierce "Piii-ka!!"
            case 110: return 0;                                  // Expression 0 (甜萌默认): Pika-Pika!
            case 111: return 5;                                  // Expression 1 (弯眼大笑)
            case 112: return 7;                                  // Expression 2 (挑眉放电)
            case 113: return 15;                                 // Expression 3 (八字委屈)
            case 114: return 16;                                 // Expression 4 (紧闭晕眩)
            case 115: return (roll < 58) ? 0 : 14;               // Finger Sumo Victory: Proud "Pika-Pika!" / "Piii-ka-chu~!"
            case 116: return (roll < 55) ? 2 : 0;                // Dog Trick Obedient Bark / Backflip Cheer: Crisp "Pika!" / "Pika-Pika!"
            default: break;
        }

        // Exact 24 Skeletal Actions Mapping (0..23) — heavily featuring iconic v00 "Pika-Pika!" on daily moves!
        switch (arg % 24) {
            case 0:  return (roll < 78) ? 0 : 3;    // 01 待机呼吸: 78% Pika-Pika!
            case 1:  return (roll < 55) ? 0 : 1;    // 02 挥手招呼: Pika-Pika! / Pi-ka-chu~!
            case 2:  return (roll < 75) ? 0 : 2;    // 03 欢呼连跳: 75% Pika-Pika!
            case 3:  return (roll < 86) ? 0 : 3;    // 04 摸头撒娇: 86% 四足小跑 Pika-Pika!
            case 4:  return 5;                      // 05 戳肚大笑: Pika-hehe-hahaha!
            case 5:  return 6;                      // 06 十万伏特: Piii-kaaa!!
            case 6:  return 7;                      // 07 铁尾劈击: Piii-ka!!
            case 7:  return 7;                      // 08 高压电球: Piii-ka!!
            case 8:  return (roll < 50) ? 0 : 8;    // 09 电光一闪: Pika-Pika! / Pi-ka!
            case 9:  return 6;                      // 10 伏特冲锋: Piii-kaaa!!
            case 10: return 9;                      // 11 捧吃树果: Pika-pika~ Pikachu~!
            case 11: return 10;                     // 12 瞌睡蜷眠: Pika... Pika...
            case 12: return 11;                     // 13 惊醒抖毛: Pika?! Pika!
            case 13: return (roll < 45) ? 12 : 13;  // 14 歪头好奇: Pi...ka? / Pi-ka-chu?
            case 14: return (roll < 50) ? 0 : 14;   // 15 卖萌比耶: Pika-Pika! / Piii-ka-chu~!
            case 15: return 0;                      // 16 四足小跑: 100% Iconic Pika-Pika!
            case 16: return (roll < 78) ? 0 : 18;   // 17 双足散步: 78% Pika-Pika!
            case 17: return (roll < 50) ? 0 : 9;    // 18 开心热舞: Pika-Pika! / Happy Sing!
            case 18: return (roll < 75) ? 0 : 2;    // 19 后空翻秀: 75% Pika-Pika!
            case 19: return 7;                      // 20 生气跺脚: Piii-ka!!
            case 20: return 15;                     // 21 委屈垂耳: Pika... Pikachu... (抽泣)
            case 21: return 16;                     // 22 晕眩转星: Piii-ka-piii-kaaa~!
            case 22: return (roll < 80) ? 0 : 4;    // 23 摇尾讨好: 80% Pika-Pika!
            case 23:
            default: return (roll < 55) ? 0 : 14;   // 24 精灵球秀: Pika-Pika! / Piii-ka-chu~!
        }
    }

    @SuppressWarnings("deprecation")
    public static void dispatchFeedback(final Context ctx, final int packedEvent) {
        if (packedEvent == 0 || ctx == null) return;
        final Context appCtx = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;
        // Offload all Binder IPC (Vibrator), SoundPool & SynthSFX off the 72Hz OpenGL stereo render thread!
        getAudioWorkerHandler().post(() -> dispatchFeedbackOnWorker(appCtx, packedEvent));
    }

    @SuppressWarnings("deprecation")
    private static void dispatchFeedbackOnWorker(final Context ctx, final int packedEvent) {
        if (!sVoicePoolInitialized) {
            initVoiceSoundPool(ctx);
        }
        final int type = (packedEvent >> 8) & 0xFF;
        final int arg = packedEvent & 0xFF;

        long nowMs = System.currentTimeMillis();
        // Keep ambient "Pika-Pika!" rare & peaceful: never interrupt an active sentence or speak within 16s of last voice!
        if (type == 8 && (nowMs < sVoiceBusyUntilMs + 1500L || nowMs - sLastAnyVoiceMs < 16000L || nowMs - sLastExplicitVoiceMs < 18000L)) {
            return;
        }

        // 1. Tactile Phone Haptics (skipped for type == 8 ambient roaming vocalizations)
        if (type != 8) {
            try {
                if (sCachedVibrator == null) {
                    sCachedVibrator = (Vibrator) ctx.getSystemService(Context.VIBRATOR_SERVICE);
                }
                if (sCachedVibrator != null && sCachedVibrator.hasVibrator()) {
                    long dur = (type == 10) ? 78L : ((type == 9) ? 85L : ((type == 3) ? 26L : (type == 6 ? 70L : (type == 2 ? 24L : 18L))));
                    if (Build.VERSION.SDK_INT >= 26) {
                        sCachedVibrator.vibrate(VibrationEffect.createOneShot(dur, VibrationEffect.DEFAULT_AMPLITUDE));
                    } else {
                        sCachedVibrator.vibrate(dur);
                    }
                }
            } catch (Throwable ignored) {
            }
        }

        if (type == 4) return; // Exit command only

        // 2. Play Authentic Real Pikachu Voice Clip via Zero-Latency SoundPool (for Pikachu Forms 0, 1, 2)
        int curForm = sLoaded ? nativeGetCurrentForm() : 0;
        boolean playedRealVoice = false;
        boolean pikaCastingUltimate = (type == 10 && (arg & 0x40) != 0);
        if (curForm != 3 && sVoicePool != null && (type != 10 || pikaCastingUltimate)) {
            int clipIdx;
            if (pikaCastingUltimate) {
                int sfxId = arg & 0x1F;
                clipIdx = (sfxId == 0 || sfxId == 10) ? 6 : ((sfxId == 8) ? 8 : 7);
            } else {
                clipIdx = selectPikachuVoiceClip(type, arg);
            }
            if (clipIdx >= 0 && clipIdx < sVoiceSoundIds.length && sVoiceSoundIds[clipIdx] != 0 && sVoiceReady[clipIdx]) {
                boolean allowInterrupt = (type == 6) || pikaCastingUltimate ||
                                         (type == 3 && arg == 102 && nowMs > sVoiceStartMs + 300L) ||
                                         (type == 1 && arg == 115) ||
                                         (type == 1 && arg < 24 && arg != 2 && arg != 11 && arg != 12 && arg != 13 && nowMs > sVoiceStartMs + 350L);
                boolean voiceStillSpeaking = (nowMs < sVoiceBusyUntilMs);
                boolean inTouchBreathGap   = (type == 2 && nowMs < sVoiceBusyUntilMs + 1800L);

                if ((voiceStillSpeaking && !allowInterrupt) || inTouchBreathGap) {
                    playedRealVoice = true;
                } else {
                    if (voiceStillSpeaking && sActiveVoiceStream != 0) {
                        try { sVoicePool.stop(sActiveVoiceStream); } catch (Throwable ignored) {}
                    }
                    float baseRate = (curForm == 1) ? 1.02f : 1.0f;
                    float jitter = (sVoiceRng.nextFloat() - 0.5f) * 0.035f;
                    float rate = Math.max(0.95f, Math.min(1.06f, baseRate + jitter));
                    float vol = (type == 8) ? 0.62f : (type == 2 ? 0.80f : 0.94f);
                    sActiveVoiceStream = sVoicePool.play(sVoiceSoundIds[clipIdx], vol, vol, 2, 0, rate);
                    playedRealVoice = (sActiveVoiceStream != 0);
                    if (playedRealVoice) {
                        int durMs = (clipIdx < PIKACHU_VOICE_DUR_MS.length) ? PIKACHU_VOICE_DUR_MS[clipIdx] : 1200;
                        sVoiceStartMs = nowMs;
                        sVoiceBusyUntilMs = nowMs + (long) (durMs / rate) + 280L;
                        sLastAnyVoiceMs = nowMs;
                        if (type != 8) {
                            sLastExplicitVoiceMs = nowMs;
                        }
                    }
                }
            }
        }

        if (type == 8 && curForm == 3) {
            return; // Keep Spirit Beast quiet during passive idle timer
        }

        boolean needLayeredElectricOrUi = (!playedRealVoice) || (type == 3) || (type == 6) || (type == 7) || (type == 10);
        if (!needLayeredElectricOrUi) return;

        // 3. Zero-Thread-Spawn Cached SynthSFX / Dual-Layer PokemonAudioEngine Playback on PikaAudioWorker!
        playCachedSynthSfxOnWorker(type, arg, playedRealVoice);
    }

    // ========================================================================
    // PokemonAudioEngine: Dual-Layer Real-Time Procedural Audio Synthesizer
    // Layer 1: Handheld Retro Electronic Oscillator (Square / Triangle / Sawtooth / Flute / Theremin)
    // Layer 2: Modern Physical Noise (White / Paul-Kellet Pink) + 2nd-Order Digital Biquad Filter
    //          (LPF / BPF / HPF Audio EQ Cookbook) + Sub-Bass Impact & Doppler Sweeps!
    // ========================================================================
    private static final class BiquadState {
        double x1, x2, y1, y2;

        double step(double x, int mode, double fc, double q, double sr) {
            if (fc < 28.0) fc = 28.0;
            if (fc > sr * 0.44) fc = sr * 0.44;
            if (q < 0.35) q = 0.35;
            double w0 = 2.0 * Math.PI * fc / sr;
            double cw = Math.cos(w0);
            double sw = Math.sin(w0);
            double alpha = sw / (2.0 * q);
            double b0, b1, b2;
            if (mode == 0) { // LPF
                b0 = (1.0 - cw) * 0.5;
                b1 = 1.0 - cw;
                b2 = (1.0 - cw) * 0.5;
            } else if (mode == 1) { // BPF (constant 0 dB peak gain)
                b0 = alpha;
                b1 = 0.0;
                b2 = -alpha;
            } else { // HPF
                b0 = (1.0 + cw) * 0.5;
                b1 = -(1.0 + cw);
                b2 = (1.0 + cw) * 0.5;
            }
            double a0 = 1.0 + alpha;
            double a1 = -2.0 * cw;
            double a2 = 1.0 - alpha;
            double y = (b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return y;
        }
    }

    private static double oscSquare(double phase) {
        return (phase - Math.floor(phase) < 0.5) ? 1.0 : -1.0;
    }

    private static double oscTriangle(double phase) {
        double p = phase - Math.floor(phase);
        return 4.0 * Math.abs(p - 0.5) - 1.0;
    }

    private static double oscSaw(double phase) {
        double p = phase - Math.floor(phase);
        return 2.0 * p - 1.0;
    }

    private static short[] synthesizeDualLayerSkillPcm(int sfxId, boolean voiceLayered, int sr) {
        float durSec;
        switch (sfxId) {
            case 0:  durSec = 1.55f; break; // thunderbolt (十万伏特)
            case 1:  durSec = 1.52f; break; // fire_blast  (大字爆炎)
            case 2:  durSec = 1.56f; break; // hydro_pump  (高压水炮)
            case 3:  durSec = 1.60f; break; // leaf_storm  (飞叶风暴)
            case 4:  durSec = 1.88f; break; // draco_meteor(流星群)
            case 5:  durSec = 1.58f; break; // psychic     (精神强念)
            default: durSec = 1.38f; break; // classic moves
        }
        int n = (int) (sr * durSec);
        short[] out = new short[n];
        Random rng = new Random(9001L + sfxId * 977L);

        // Pre-build White & Paul-Kellet 3-pole Pink Noise buffers (AudioBuffer equivalent)
        double[] whiteBuf = new double[n];
        double[] pinkBuf  = new double[n];
        double pk0 = 0.0, pk1 = 0.0, pk2 = 0.0;
        for (int i = 0; i < n; i++) {
            double w = rng.nextDouble() * 2.0 - 1.0;
            whiteBuf[i] = w;
            pk0 = 0.99765 * pk0 + w * 0.0990460;
            pk1 = 0.96300 * pk1 + w * 0.2965164;
            pk2 = 0.57000 * pk2 + w * 1.0526913;
            pinkBuf[i] = (pk0 + pk1 + pk2 + w * 0.1848) * 0.22;
        }

        BiquadState bqMain  = new BiquadState();
        BiquadState bqSpark = new BiquadState();
        double ph1 = 0.0, ph2 = 0.0, phSub = 0.0;
        int crackleRem = 0;
        double gain = voiceLayered ? 13800.0 : 18500.0;

        for (int i = 0; i < n; i++) {
            double t = (double) i / sr;
            double dt = 1.0 / sr;
            double wN = whiteBuf[i];
            double pN = pinkBuf[i];
            double layer1 = 0.0;
            double layer2 = 0.0;

            switch (sfxId) {
                case 0: { // ⚡ thunderbolt (十万伏特: Square Arpeggio -> High-Pass Snap + BPF Plasma Arc + Sub-Bass)
                    if (t < 0.35) {
                        double u = t / 0.35;
                        double[] notes = {659.25, 880.0, 1318.5, 1760.0};
                        double f = notes[Math.min(3, (int) (u * 8.0) % 4)] * (1.0 + 0.22 * u);
                        ph1 += f * dt;
                        double gate = (((int) (t * 32.0) & 1) == 0) ? 1.0 : 0.35;
                        layer1 = oscSquare(ph1) * gate * Math.sin(u * Math.PI * 0.95) * 0.52;
                        layer2 = bqSpark.step(wN, 2, 2600.0 + 1800.0 * u, 1.8, sr) * (0.20 * u);
                    } else if (t < 1.10) {
                        double st = t - 0.35;
                        double u  = st / 0.75;
                        // Crisp High-Pass initial lightning snap + 30ms arc re-strikes!
                        double snapEnv = Math.exp(-st * 28.0) + (((i % (int)(sr * 0.030)) < (int)(sr * 0.005)) ? 0.42 : 0.0);
                        double snap = bqSpark.step(wN, 2, 2800.0, 1.4, sr) * snapEnv;
                        double arcFc = 780.0 + 1450.0 * (0.5 + 0.5 * Math.sin(st * 38.0));
                        double plasma = bqMain.step(wN, 1, arcFc, 2.5, sr);
                        ph1 += 120.0 * dt;
                        double hum = oscSaw(ph1) * 0.25;
                        double env = 1.0 - 0.35 * u;
                        layer2 = (snap * 0.65 + plasma * 0.80 + hum) * env;
                    } else {
                        double st = (t - 1.10) / 0.45;
                        double subF = 92.0 * Math.exp(-st * 3.4) + 24.0;
                        phSub += subF * dt;
                        double sub = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 3.6);
                        double tail = bqSpark.step(wN, 2, 3200.0, 2.0, sr) * (((i % 220) < 18) ? (1.0 - st) * 0.55 : 0.05);
                        layer2 = sub * 0.92 + tail;
                    }
                    break;
                }

                case 1: { // 🔥 fire_blast (大字爆炎: Triangle 300->900Hz -> BPF Pink Flame Wall -> 95->24Hz Boom + 8ms Crackles)
                    if (t < 0.35) {
                        double u = t / 0.35;
                        double f = 300.0 + 600.0 * (u * u);
                        ph1 += f * dt;
                        layer1 = oscTriangle(ph1) * Math.min(1.0, t * 40.0) * 0.62;
                        layer2 = bqMain.step(pN, 1, 280.0 + 500.0 * u, 1.2, sr) * 0.35 * u;
                    } else if (t < 0.95) {
                        double u = (t - 0.35) / 0.60;
                        double spinMod = 0.68 + 0.32 * Math.sin(2.0 * Math.PI * 10.5 * (t - 0.35));
                        double fc = 340.0 + 860.0 * u + 180.0 * Math.sin(t * 24.0);
                        double roar = bqMain.step(pN, 1, fc, 1.35, sr) * 1.65 * spinMod;
                        ph1 += (180.0 + 90.0 * u) * dt;
                        layer1 = oscTriangle(ph1) * 0.16;
                        layer2 = roar;
                    } else {
                        double st = (t - 0.95) / 0.57;
                        // Low-frequency ground detonation 95Hz -> 24Hz!
                        double subF = 24.0 + 71.0 * Math.exp(-st * 5.2);
                        phSub += subF * dt;
                        double subBoom = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 3.2);
                        double afterburn = bqMain.step(pN, 0, 680.0 * (1.0 - 0.55 * st) + 140.0, 0.9, sr) * (1.0 - st) * 1.3;
                        // Random 8ms (192 samples @ 24kHz) high-frequency ember crackle spikes!
                        if (crackleRem <= 0 && rng.nextDouble() < 0.014 * (1.0 - st * 0.6)) {
                            crackleRem = (int) (0.008 * sr);
                        }
                        double crackle = 0.0;
                        if (crackleRem > 0) {
                            crackleRem--;
                            crackle = bqSpark.step(wN, 2, 3900.0, 1.8, sr) * 0.85 * (1.0 - st * 0.5);
                        }
                        layer2 = subBoom * 0.95 + afterburn * 0.72 + crackle;
                    }
                    break;
                }

                case 2: { // 🌊 hydro_pump (高压水炮: Retro Bubble Arpeggio -> Surging Twin-Spiral BPF Jet -> Splash Impact)
                    if (t < 0.30) {
                        double u = t / 0.30;
                        double[] notes = {392.0, 523.25, 659.25, 1046.5};
                        double f = notes[Math.min(3, (int) (u * 7.5) % 4)];
                        ph1 += f * dt;
                        layer1 = (0.6 * oscTriangle(ph1) + 0.4 * oscSquare(ph1)) * Math.sin(u * Math.PI) * 0.52;
                        layer2 = bqMain.step(wN, 1, 900.0 - 500.0 * u, 3.0, sr) * 0.35;
                    } else if (t < 1.10) {
                        double u = (t - 0.30) / 0.80;
                        double spiralSweep = 540.0 + 1320.0 * (0.5 + 0.5 * Math.sin(u * Math.PI * 5.0));
                        double jet = bqMain.step(wN * 0.65 + pN * 0.55, 1, spiralSweep, 2.1, sr) * 1.55;
                        double foam = bqSpark.step(wN, 2, 2600.0, 1.2, sr) * 0.32;
                        phSub += (74.0 + 12.0 * Math.sin(t * 16.0)) * dt;
                        double hydroSub = Math.sin(2.0 * Math.PI * phSub) * 0.42;
                        layer2 = (jet + foam + hydroSub) * (1.0 - 0.20 * u);
                    } else {
                        double st = (t - 1.10) / 0.46;
                        double subF = 30.0 + 62.0 * Math.exp(-st * 5.0);
                        phSub += subF * dt;
                        double thud = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 3.8);
                        double splash = bqMain.step(wN, 1, 1650.0 * Math.exp(-st * 2.2) + 320.0, 1.5, sr) * (1.0 - st) * 1.15;
                        layer2 = thud * 0.85 + splash * 0.85;
                    }
                    break;
                }

                case 3: { // 🍃 leaf_storm (飞叶风暴: Flute Vibrato Up-Sweep -> BPF 400->1600Hz Tornado + HPF Razor Leaf Cuts!)
                    if (t < 0.35) {
                        double u = t / 0.35;
                        double vib = 1.0 + 0.032 * Math.sin(2.0 * Math.PI * 7.5 * t);
                        double f = (520.0 + 780.0 * smooth01(u)) * vib;
                        ph1 += f * dt;
                        layer1 = (0.78 * Math.sin(2.0 * Math.PI * ph1) + 0.22 * Math.sin(4.0 * Math.PI * ph1))
                                * Math.sin(u * Math.PI * 0.92) * 0.58;
                        layer2 = bqMain.step(pN, 1, 400.0 + 350.0 * u, 2.2, sr) * 0.40 * u;
                    } else if (t < 1.15) {
                        double u = (t - 0.35) / 0.80;
                        double windFc = 400.0 + 1200.0 * (0.55 * u + 0.45 * (0.5 + 0.5 * Math.sin(u * Math.PI * 3.5)));
                        double gale = bqMain.step(pN * 0.7 + wN * 0.5, 1, windFc, 2.4, sr) * 1.55;
                        // Dense High-Pass short razor-leaf slicing pulses ("刷刷" every ~28ms)!
                        double slicePhase = ((t - 0.35) % 0.028) / 0.028;
                        double sliceEnv = (slicePhase < 0.42) ? Math.sin((slicePhase / 0.42) * Math.PI) : 0.0;
                        double razorCut = bqSpark.step(wN, 2, 3400.0 + 900.0 * u, 1.9, sr) * sliceEnv * 0.92;
                        layer2 = gale + razorCut;
                    } else {
                        double st = (t - 1.15) / 0.45;
                        phSub += (32.0 + 52.0 * Math.exp(-st * 4.5)) * dt;
                        double gustHit = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 4.0) * 0.75;
                        double flutter = bqSpark.step(wN, 1, 2200.0 - 900.0 * st, 2.5, sr)
                                * (0.5 + 0.5 * Math.sin(t * 48.0)) * (1.0 - st) * 0.65;
                        layer2 = gustHit + flutter;
                    }
                    break;
                }

                case 4: { // ☄️ draco_meteor (流星群: Dramatic Sawtooth Minor Glide -> 8 Doppler Whistles 1200->300Hz + 85->22Hz Booms!)
                    if (t < 0.45) {
                        double u = t / 0.45;
                        // Dramatic minor-key descending Sawtooth glide (392Hz -> 185Hz)!
                        double f = 392.0 * Math.pow(0.47, u);
                        ph1 += f * dt;
                        ph2 += (f * 1.1892) * dt; // Minor third interval!
                        layer1 = (0.62 * oscSaw(ph1) + 0.38 * oscSaw(ph2)) * Math.sin(u * Math.PI * 0.96) * 0.48;
                        layer2 = bqMain.step(pN, 0, 320.0 + 420.0 * u, 1.4, sr) * 0.55;
                    } else {
                        double sumWhistle = 0.0;
                        double sumBoom = 0.0;
                        for (int m = 0; m < 8; m++) {
                            double spawnT = 0.45 + m * 0.090;
                            double impT   = spawnT + 0.34;
                            if (t >= spawnT && t < impT) {
                                double mu = (t - spawnT) / 0.34;
                                // Doppler falling whistle 1200Hz -> 300Hz!
                                double wf = 1200.0 - 900.0 * (mu * mu);
                                sumWhistle += Math.sin(2.0 * Math.PI * (wf * (t - spawnT) * 0.65 + m * 1.1))
                                        * Math.sin(mu * Math.PI) * 0.24;
                            }
                            if (t >= impT && t < impT + 0.38) {
                                double bt = (t - impT) / 0.38;
                                // Staggered ultra-low sub-bass explosion 85Hz -> 22Hz!
                                double bf = 22.0 + 63.0 * Math.exp(-bt * 6.0);
                                sumBoom += Math.sin(2.0 * Math.PI * bf * (t - impT) * 1.4) * Math.exp(-bt * 4.2) * 0.58;
                            }
                        }
                        double rumble = bqMain.step(pN, 0, 440.0, 1.1, sr) * (1.0 - smooth01((t - 1.35) / 0.53)) * 0.85;
                        layer1 = sumWhistle;
                        layer2 = sumBoom + rumble;
                    }
                    break;
                }

                case 5: { // 🔮 psychic (精神强念: Sci-Fi Theremin Vibrato -> Binaural Phase Beat -> Vacuum Implode + Heavy Slam!)
                    if (t < 0.35) {
                        double u = t / 0.35;
                        double vib = 38.0 * Math.sin(2.0 * Math.PI * 8.5 * t);
                        double f = 920.0 + 540.0 * u + vib;
                        ph1 += f * dt;
                        layer1 = (0.75 * Math.sin(2.0 * Math.PI * ph1) + 0.25 * oscTriangle(ph1 * 0.5))
                                * Math.sin(u * Math.PI * 0.95) * 0.58;
                    } else if (t < 1.15) {
                        double u = (t - 0.35) / 0.80;
                        // Binaural phase-beating telekinetic levitation hum + resonant BPF holo-ring sweep!
                        double fA = 432.0 + 24.0 * Math.sin(t * 7.0);
                        double fB = fA + 8.5; // 8.5Hz phase beat!
                        ph1 += fA * dt;
                        ph2 += fB * dt;
                        layer1 = (Math.sin(2.0 * Math.PI * ph1) + Math.sin(2.0 * Math.PI * ph2)) * 0.28;
                        double ringFc = 680.0 + 1180.0 * (0.5 + 0.5 * Math.sin(u * Math.PI * 4.0));
                        layer2 = bqMain.step(wN, 1, ringFc, 4.0, sr) * 0.95;
                    } else if (t < 1.28) {
                        // Rapid inward vacuum implosion reverse-sweep!
                        double iu = (t - 1.15) / 0.13;
                        double f = 280.0 + 1480.0 * (iu * iu);
                        ph1 += f * dt;
                        layer1 = oscSaw(ph1) * iu * 0.55;
                        layer2 = bqMain.step(wN, 1, f, 3.2, sr) * iu * 1.1;
                    } else {
                        // Heavy telekinetic ground slam!
                        double st = (t - 1.28) / 0.30;
                        double subF = 22.0 + 74.0 * Math.exp(-st * 5.8);
                        phSub += subF * dt;
                        double slam = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 3.8);
                        double shock = bqMain.step(pN, 0, 520.0 * (1.0 - st) + 90.0, 1.2, sr) * (1.0 - st);
                        layer2 = slam * 0.98 + shock * 0.70;
                    }
                    break;
                }

                case 6: { // ❄️ ice_beam (冰冻光束: Crystalline Chime Arpeggio + HPF Frost Shatter)
                    double u = t / durSec;
                    if (t < 0.32) {
                        double[] chime = {1046.5, 1318.5, 1567.98, 2093.0};
                        ph1 += chime[(int) (t * 22.0) % 4] * dt;
                        layer1 = Math.sin(2.0 * Math.PI * ph1) * 0.55;
                    } else {
                        ph1 += (1480.0 + 220.0 * Math.sin(t * 35.0)) * dt;
                        layer1 = Math.sin(2.0 * Math.PI * ph1) * (1.0 - u) * 0.32;
                        layer2 = bqSpark.step(wN, 2, 2900.0, 2.2, sr) * (1.0 - u) * 0.95;
                    }
                    break;
                }

                case 7: { // 🧪 sludge_bomb (污泥炸弹: Bubbling Acid Glugs + Viscous BPF Splash)
                    double u = t / durSec;
                    double glugF = 160.0 + 190.0 * Math.abs(Math.sin(t * 19.0));
                    ph1 += glugF * dt;
                    layer1 = oscTriangle(ph1) * (1.0 - u * 0.7) * 0.45;
                    layer2 = bqMain.step(pN, 1, 380.0 + 520.0 * Math.sin(t * 14.0) * Math.sin(t * 14.0), 2.6, sr) * (1.0 - u * 0.6) * 1.3;
                    break;
                }

                case 9: { // 🔥 flamethrower (喷射火焰)
                    double u = t / durSec;
                    if (t < 0.28) {
                        ph1 += (260.0 + 480.0 * (t / 0.28)) * dt;
                        layer1 = oscTriangle(ph1) * 0.50;
                    } else {
                        layer2 = bqMain.step(pN, 1, 460.0 + 520.0 * Math.sin(u * Math.PI), 1.3, sr) * (1.0 - u * 0.5) * 1.55;
                    }
                    break;
                }

                case 10: { // 💥 volt_tackle (伏特攻击)
                    double u = t / durSec;
                    ph1 += (480.0 + 920.0 * Math.abs(Math.sin(t * 18.0))) * dt;
                    layer1 = oscSquare(ph1) * (1.0 - u * 0.5) * 0.38;
                    double rush = bqMain.step(wN, 1, 1100.0 + 900.0 * u, 2.0, sr) * 0.85;
                    double hit = (t >= 0.72) ? Math.sin(2.0 * Math.PI * (26.0 + 70.0 * Math.exp(-(t - 0.72) * 6.0)) * (t - 0.72)) * Math.exp(-(t - 0.72) * 3.8) : 0.0;
                    layer2 = rush * (1.0 - u * 0.4) + hit * 0.95;
                    break;
                }

                default: { // 💨🗡️🐉 physical_impact (电光一闪 / 铁尾 / 龙之爪)
                    if (t < 0.68) {
                        double u = t / 0.68;
                        ph1 += (420.0 + 760.0 * u) * dt;
                        layer1 = oscTriangle(ph1) * Math.sin(u * Math.PI) * 0.45;
                        layer2 = bqMain.step(wN, 1, 900.0 + 1200.0 * u, 2.2, sr) * Math.sin(u * Math.PI) * 0.75;
                    } else {
                        double st = (t - 0.68) / (durSec - 0.68);
                        phSub += (28.0 + 86.0 * Math.exp(-st * 6.5)) * dt;
                        double punch = Math.sin(2.0 * Math.PI * phSub) * Math.exp(-st * 4.2);
                        double slash = bqSpark.step(wN, 2, 2200.0 * Math.exp(-st * 2.5) + 400.0, 1.6, sr) * Math.exp(-st * 4.0);
                        layer2 = punch * 0.95 + slash * 0.80;
                    }
                    break;
                }
            }

            // Soft-clipping console limiter so HDR transient peaks punch hard without harsh digital clipping!
            double mix = (layer1 + layer2);
            double shaped = Math.tanh(mix * 1.18);
            int iv = (int) Math.round(shaped * gain);
            if (iv > 32767) iv = 32767;
            else if (iv < -32767) iv = -32767;
            out[i] = (short) iv;
        }
        return out;
    }

    private static double smooth01(double x) {
        if (x <= 0.0) return 0.0;
        if (x >= 1.0) return 1.0;
        return x * x * (3.0 - 2.0 * x);
    }

    private static synchronized short[] ensureDualLayerSkillPcmCached(int sfxId, boolean voiceLayered) {
        final int sampleRate = 24000;
        int cacheKey = ((voiceLayered ? 1 : 0) << 16) | (10 << 8) | (sfxId & 0x1F);
        short[] pcm = sSynthPcmCache.get(cacheKey);
        if (pcm == null) {
            pcm = synthesizeDualLayerSkillPcm(sfxId & 0x1F, voiceLayered, sampleRate);
            if (sSynthPcmCache.size() < 96) {
                sSynthPcmCache.put(cacheKey, pcm);
            }
        }
        return pcm;
    }

    private static void playCachedSynthSfxOnWorker(int type, int arg, boolean voiceLayered) {
        try {
            final int sampleRate = 24000;
            short[] pcm;
            if (type == 10) {
                pcm = ensureDualLayerSkillPcmCached(arg & 0x1F, voiceLayered);
            } else {
                int normArg = (type == 7) ? (arg & 7) : ((type == 9) ? (arg & 7) : (arg % 8));
                int cacheKey = ((voiceLayered ? 1 : 0) << 16) | ((type & 0xFF) << 8) | (normArg & 0xFF);
                pcm = sSynthPcmCache.get(cacheKey);
                if (pcm == null) {
                    final float durationSec = (type == 9)
                            ? ((normArg == 0) ? 0.78f : (normArg == 1 ? 0.86f : (normArg == 3 ? 0.60f : 0.44f)))
                            : ((type == 6) ? 0.52f : (type == 2 ? 0.34f : 0.24f));
                    final int numSamples = (int) (sampleRate * durationSec);
                    pcm = new short[numSamples];
                    Random rng = new Random(normArg * 131L + type * 17L);

                    final double masterGain = (voiceLayered && (type == 3 || type == 6)) ? 6800.0
                            : ((type == 9) ? 16800.0 : 13200.0);

                    double fireLp = 0.0;
                    for (int i = 0; i < numSamples; i++) {
                        double t = (double) i / sampleRate;
                        double sample;

                        if (type == 9) {
                            double u = t / durationSec;
                            if (normArg == 0) {
                                double f = (u < 0.28) ? (130.0 + 95.0 * (u / 0.28)) : (225.0 - 125.0 * ((u - 0.28) / 0.72));
                                double growl = 1.0 + 0.38 * Math.sin(2.0 * Math.PI * 34.0 * t);
                                double saw = (2.0 * ((f * t) - Math.floor(0.5 + f * t)));
                                double sub = Math.sin(2.0 * Math.PI * (f * 0.5) * t);
                                double breath = (rng.nextDouble() * 2.0 - 1.0) * 0.35;
                                double env = Math.sin(Math.min(1.0, u) * Math.PI) * Math.min(1.0, t * 45.0);
                                sample = (0.50 * saw * growl + 0.32 * sub + 0.18 * breath) * env;
                            } else if (normArg == 1) {
                                double rawN = rng.nextDouble() * 2.0 - 1.0;
                                fireLp = fireLp * 0.86 + rawN * 0.14;
                                double whoosh = Math.sin(2.0 * Math.PI * (110.0 + 55.0 * Math.sin(t * 9.0)) * t);
                                double crackle = ((i % 170) < 12) ? (rawN * 0.55) : 0.0;
                                double env = Math.sin(Math.min(1.0, u) * Math.PI) * Math.min(1.0, t * 30.0);
                                sample = (0.62 * fireLp * 2.4 + 0.22 * whoosh + 0.16 * crackle) * env;
                            } else if (normArg == 2 || normArg == 4) {
                                double sweep = 640.0 * Math.exp(-t * 9.5) + 68.0;
                                double punch = Math.sin(2.0 * Math.PI * sweep * t);
                                double crunch = (rng.nextDouble() * 2.0 - 1.0) * Math.exp(-t * 11.0);
                                double env = Math.exp(-u * 3.4) * Math.min(1.0, t * 180.0);
                                sample = (0.65 * punch + 0.35 * crunch) * env;
                            } else {
                                double rawN = rng.nextDouble() * 2.0 - 1.0;
                                fireLp = fireLp * 0.72 + rawN * 0.28;
                                double blade = Math.sin(2.0 * Math.PI * (780.0 + 340.0 * Math.sin(t * 22.0)) * t);
                                double pulse = 0.55 + 0.45 * Math.sin(2.0 * Math.PI * 5.0 * t);
                                double env = Math.sin(Math.min(1.0, u) * Math.PI);
                                sample = (0.58 * fireLp * 1.8 + 0.42 * blade) * pulse * env;
                            }
                        } else if (type == 3 || type == 6) {
                            double u = t / durationSec;
                            double sweep = (type == 6) ? (420.0 + 960.0 * (1.0 - u * 0.55)) : (880.0 + 520.0 * Math.sin(t * 95.0));
                            double buzz = Math.sin(2.0 * Math.PI * sweep * t)
                                    + 0.55 * Math.sin(2.0 * Math.PI * (sweep * 1.98) * t);
                            double spark = (rng.nextDouble() * 2.0 - 1.0) * ((i % 90 < 28) ? 0.65 : 0.12);
                            double env = Math.exp(-u * (type == 6 ? 2.5 : 5.5)) * Math.min(1.0, t * 140.0);
                            sample = (0.55 * buzz + 0.45 * spark) * env;
                        } else if (type == 7) {
                            double f = 523.25 + (normArg % 8) * 55.0;
                            double env = Math.exp(-t * 12.0) * Math.min(1.0, t * 150.0);
                            sample = env * (0.65 * Math.sin(2.0 * Math.PI * f * t)
                                    + 0.35 * Math.sin(2.0 * Math.PI * f * 1.5 * t));
                        } else {
                            double u = t / durationSec;
                            double f = 620.0 + 440.0 * Math.sin(u * Math.PI * 1.2) + ((normArg % 5) * 45.0);
                            double env = Math.sin(Math.min(1.0, u) * Math.PI);
                            sample = env * (0.58 * Math.sin(2.0 * Math.PI * f * t)
                                    + 0.30 * Math.sin(2.0 * Math.PI * f * 1.50 * t)
                                    + 0.12 * Math.sin(2.0 * Math.PI * f * 2.02 * t));
                        }

                        int iv = (int) Math.round(sample * masterGain);
                        if (iv > 32767) iv = 32767;
                        else if (iv < -32767) iv = -32767;
                        pcm[i] = (short) iv;
                    }
                    if (sSynthPcmCache.size() < 96) {
                        sSynthPcmCache.put(cacheKey, pcm);
                    }
                }
            }

            // Cap concurrent static AudioTracks to <= 3 so AudioFlinger tracks can never be exhausted!
            while (sActiveSynthTracks.size() >= 3) {
                AudioTrack oldest = sActiveSynthTracks.pollFirst();
                if (oldest != null) {
                    try { oldest.stop(); } catch (Throwable ignored) {}
                    try { oldest.release(); } catch (Throwable ignored) {}
                }
            }

            if (sGameAudioAttrs == null) {
                sGameAudioAttrs = XrealAudioRouter.newGameAudioAttributes(AudioAttributes.CONTENT_TYPE_SONIFICATION);
            }
            if (sSynthAudioFormat == null) {
                sSynthAudioFormat = new AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sampleRate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .build();
            }

            final AudioTrack track = new AudioTrack.Builder()
                    .setAudioAttributes(sGameAudioAttrs)
                    .setAudioFormat(sSynthAudioFormat)
                    .setBufferSizeInBytes(pcm.length * 2)
                    .setTransferMode(AudioTrack.MODE_STATIC)
                    .build();
            XrealAudioRouter.bindAudioTrack(sAudioAppCtx, track);
            track.write(pcm, 0, pcm.length);
            track.play();
            sActiveSynthTracks.addLast(track);

            long releaseDelayMs = (pcm.length * 1000L) / sampleRate + 80L;
            getAudioWorkerHandler().postDelayed(() -> {
                sActiveSynthTracks.remove(track);
                try { track.release(); } catch (Throwable ignored) {}
            }, releaseDelayMs);
        } catch (Throwable ignored) {
        }
    }
}
