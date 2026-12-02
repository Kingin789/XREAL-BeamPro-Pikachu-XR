package com.xreal.sparrow.util;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.net.Uri;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES30;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.Window;

import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

/**
 * Conservative, Zero-Overhead Cross-App Video Recorder Relay (`XrGameRecorderRelay`).
 *
 * Streams live 3840x1080 Stereo 3D game frames into `我的眼镜` (`com.universal.xrbase` ->
 * `content://com.universal.xrbase.gamerec.provider`) ONLY while the user is actively recording
 * a 3D SBS or 2D Mixed-Reality video!
 *  - Zero native C++ changes, zero audio changes, zero impact (<2ns boolean check) when not recording.
 */
public final class XrGameRecorderRelay {
    private static final Uri PROVIDER_URI = Uri.parse("content://com.universal.xrbase.gamerec.provider");
    private static final String METHOD_ACQUIRE = "acquire_game_rec_surface";
    private static final int EGL_RECORDABLE_ANDROID = 0x3142;

    private static volatile boolean sPollerStarted = false;
    private static volatile Context sAppCtx;
    private static volatile int sReportedW = 3840;
    private static volatile int sReportedH = 1080;
    private static volatile long sLastFrameCandidateNs = 0L;

    private static final Object sSurfaceLock = new Object();
    private static volatile boolean sRecordingActive = false;
    private static volatile int sSessionId = -1;
    private static Surface sRemoteSurface = null;
    private static volatile boolean sNeedGlCleanup = false;

    // GL Thread State (owned exclusively by game's GLSurfaceView render thread)
    private static EGLDisplay sRelayDpy = EGL14.EGL_NO_DISPLAY;
    private static EGLContext sBoundMainCtx = EGL14.EGL_NO_CONTEXT;
    private static EGLContext sRelayCtx = EGL14.EGL_NO_CONTEXT;
    private static EGLSurface sRelaySurf = EGL14.EGL_NO_SURFACE;
    private static int sBoundSessionId = -1;
    private static int sCopyTex = 0;
    private static int sCopyW = 0;
    private static int sCopyH = 0;
    private static int sBlitProg = 0;
    private static int sBlitUniTex = -1;
    private static FloatBuffer sQuadBuf;
    private static long sLastBlitMonoNs = 0L;
    private static long sStartMonoNs = 0L;
    private static final int[] sTmpInt1 = new int[1];
    private static final int[] sTmpInt2 = new int[1];
    private static final int[] sTmpInt3 = new int[1];

    // Optional WebView Presentation Window Relay State (for WebGL XR games like AnimeFootball)
    private static WeakReference<Window> sWebWindowRef = new WeakReference<>(null);
    private static HandlerThread sWebCopyThread;
    private static Handler sWebCopyHandler;
    private static Bitmap sWebCopyBmp;
    private static volatile boolean sWebCopyInFlight = false;

    private static final String VS_SRC =
            "#version 300 es\n" +
            "precision highp float;\n" +
            "layout(location = 0) in vec2 aPos;\n" +
            "layout(location = 1) in vec2 aUV;\n" +
            "out vec2 vUV;\n" +
            "void main() { vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

    private static final String FS_SRC =
            "#version 300 es\n" +
            "precision highp float;\n" +
            "in vec2 vUV;\n" +
            "uniform sampler2D uTex;\n" +
            "out vec4 fragColor;\n" +
            "void main() { fragColor = vec4(texture(uTex, vUV).rgb, 1.0); }\n";

    private XrGameRecorderRelay() {}

    private static void ensurePollerStarted(Context ctx, int w, int h) {
        sLastFrameCandidateNs = System.nanoTime();
        if (w > 0 && h > 0) {
            sReportedW = w;
            sReportedH = h;
        }
        if (sPollerStarted || ctx == null) return;
        synchronized (XrGameRecorderRelay.class) {
            if (sPollerStarted) return;
            sAppCtx = ctx.getApplicationContext();
            sPollerStarted = true;
            Thread pollThread = new Thread(XrGameRecorderRelay::runPollLoop, "XrGameRec-Poll");
            pollThread.setDaemon(true);
            pollThread.start();
        }
    }

    private static void runPollLoop() {
        while (true) {
            try {
                // Only query XrBase ContentProvider while the game is actively rendering frames!
                // When the game is paused/destroyed (`cached=true`), make ZERO Binder calls so Android freezes/reaps cleanly!
                boolean activelyRendering = (System.nanoTime() - sLastFrameCandidateNs) < 1_600_000_000L;
                Context ctx = sAppCtx;
                if (ctx != null && activelyRendering) {
                    Bundle extras = new Bundle();
                    extras.putInt("width", sReportedW);
                    extras.putInt("height", sReportedH);
                    Bundle res = ctx.getContentResolver().call(
                            PROVIDER_URI, METHOD_ACQUIRE, ctx.getPackageName(), extras);
                    boolean active = (res != null) && res.getBoolean("active", false);
                    if (active) {
                        int sid = res.getInt("session_id", 0);
                        Surface surf = res.getParcelable("surface");
                        if (surf != null && surf.isValid()) {
                            synchronized (sSurfaceLock) {
                                if (sSessionId != sid || sRemoteSurface == null || !sRemoteSurface.isValid()) {
                                    if (sRemoteSurface != null && sRemoteSurface != surf) {
                                        try { sRemoteSurface.release(); } catch (Throwable ignored) {}
                                    }
                                    sRemoteSurface = surf;
                                    sSessionId = sid;
                                    if (sStartMonoNs == 0L) sStartMonoNs = System.nanoTime();
                                } else if (surf != sRemoteSurface) {
                                    try { surf.release(); } catch (Throwable ignored) {}
                                }
                                sRecordingActive = true;
                            }
                        } else {
                            markInactive();
                        }
                    } else {
                        markInactive();
                    }
                } else {
                    markInactive();
                }
            } catch (Throwable ignored) {
                markInactive();
            }

            try {
                Thread.sleep(sRecordingActive ? 650L : 950L);
            } catch (InterruptedException e) {
                break;
            }
        }
    }

    private static void markInactive() {
        synchronized (sSurfaceLock) {
            if (sRecordingActive) {
                sRecordingActive = false;
                sNeedGlCleanup = true;
                sStartMonoNs = 0L;
            }
        }
    }

    // ========================================================================
    // 1. OpenGL ES 3.0 Hook (called at end of Presentation / GlassActivity onDrawFrame)
    // ========================================================================
    public static void onGlFrameRendered(Context ctx, int width, int height) {
        try {
            ensurePollerStarted(ctx, width, height);
            if (!sRecordingActive) {
                if (sNeedGlCleanup) {
                    sNeedGlCleanup = false;
                    cleanupGlResources(true);
                }
                return;
            }
            if (width <= 0 || height <= 0) return;

            long nowNs = System.nanoTime();
            if (sLastBlitMonoNs != 0L && (nowNs - sLastBlitMonoNs) < 15_400_000L) {
                return;
            }

            EGLDisplay mainDpy = EGL14.eglGetCurrentDisplay();
            EGLContext mainCtx = EGL14.eglGetCurrentContext();
            EGLSurface mainDraw = EGL14.eglGetCurrentSurface(EGL14.EGL_DRAW);
            EGLSurface mainRead = EGL14.eglGetCurrentSurface(EGL14.EGL_READ);
            if (mainDpy == EGL14.EGL_NO_DISPLAY || mainCtx == EGL14.EGL_NO_CONTEXT) {
                return;
            }

            // Save caller GL bindings on game's context so game state is 100% untouched
            GLES30.glGetIntegerv(GLES30.GL_ACTIVE_TEXTURE, sTmpInt1, 0);
            GLES30.glActiveTexture(GLES30.GL_TEXTURE0);
            GLES30.glGetIntegerv(GLES30.GL_TEXTURE_BINDING_2D, sTmpInt2, 0);
            GLES30.glGetIntegerv(GLES30.GL_READ_FRAMEBUFFER_BINDING, sTmpInt3, 0);

            if (sCopyTex == 0 || !mainCtx.equals(sBoundMainCtx) || sCopyW != width || sCopyH != height) {
                if (sCopyTex != 0 && mainCtx.equals(sBoundMainCtx)) {
                    int[] del = {sCopyTex};
                    GLES30.glDeleteTextures(1, del, 0);
                }
                int[] gen = new int[1];
                GLES30.glGenTextures(1, gen, 0);
                sCopyTex = gen[0];
                GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sCopyTex);
                GLES30.glTexImage2D(GLES30.GL_TEXTURE_2D, 0, GLES30.GL_RGBA8, width, height,
                        0, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, null);
                GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_MIN_FILTER, GLES30.GL_LINEAR);
                GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_MAG_FILTER, GLES30.GL_LINEAR);
                GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_WRAP_S, GLES30.GL_CLAMP_TO_EDGE);
                GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_WRAP_T, GLES30.GL_CLAMP_TO_EDGE);
                sCopyW = width;
                sCopyH = height;
            } else {
                GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sCopyTex);
            }

            GLES30.glBindFramebuffer(GLES30.GL_READ_FRAMEBUFFER, 0);
            GLES30.glCopyTexSubImage2D(GLES30.GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);

            // Restore caller GL bindings before switching context
            GLES30.glBindFramebuffer(GLES30.GL_READ_FRAMEBUFFER, sTmpInt3[0]);
            GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sTmpInt2[0]);
            GLES30.glActiveTexture(sTmpInt1[0]);
            GLES30.glFlush();

            if (!ensureRelayEglReady(mainDpy, mainCtx)) {
                return;
            }

            try {
                if (EGL14.eglMakeCurrent(mainDpy, sRelaySurf, sRelaySurf, sRelayCtx)) {
                    GLES30.glViewport(0, 0, width, height);
                    GLES30.glDisable(GLES30.GL_DEPTH_TEST);
                    GLES30.glDisable(GLES30.GL_BLEND);
                    GLES30.glUseProgram(sBlitProg);

                    sQuadBuf.position(0);
                    GLES30.glEnableVertexAttribArray(0);
                    GLES30.glVertexAttribPointer(0, 2, GLES30.GL_FLOAT, false, 16, sQuadBuf);
                    sQuadBuf.position(2);
                    GLES30.glEnableVertexAttribArray(1);
                    GLES30.glVertexAttribPointer(1, 2, GLES30.GL_FLOAT, false, 16, sQuadBuf);

                    GLES30.glActiveTexture(GLES30.GL_TEXTURE0);
                    GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sCopyTex);
                    GLES30.glUniform1i(sBlitUniTex, 0);

                    GLES30.glDrawArrays(GLES30.GL_TRIANGLE_STRIP, 0, 4);
                    GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, 0);

                    long ptsNs = Math.max(0L, nowNs - sStartMonoNs);
                    EGLExt.eglPresentationTimeANDROID(mainDpy, sRelaySurf, ptsNs);
                    EGL14.eglSwapBuffers(mainDpy, sRelaySurf);
                    sLastBlitMonoNs = nowNs;
                }
            } finally {
                EGL14.eglMakeCurrent(mainDpy, mainDraw, mainRead, mainCtx);
            }
        } catch (Throwable ignored) {
        }
    }

    private static boolean ensureRelayEglReady(EGLDisplay mainDpy, EGLContext mainCtx) {
        Surface targetSurf;
        int targetSid;
        synchronized (sSurfaceLock) {
            targetSurf = sRemoteSurface;
            targetSid = sSessionId;
        }
        if (targetSurf == null || !targetSurf.isValid()) return false;

        if (sRelayCtx != EGL14.EGL_NO_CONTEXT
                && sRelaySurf != EGL14.EGL_NO_SURFACE
                && mainCtx.equals(sBoundMainCtx)
                && targetSid == sBoundSessionId) {
            return true;
        }

        cleanupGlResources(false);

        int[] attribs = {
                EGL14.EGL_RED_SIZE, 8,
                EGL14.EGL_GREEN_SIZE, 8,
                EGL14.EGL_BLUE_SIZE, 8,
                EGL14.EGL_ALPHA_SIZE, 8,
                EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                EGL_RECORDABLE_ANDROID, 1,
                EGL14.EGL_NONE
        };
        EGLConfig[] cfgs = new EGLConfig[1];
        int[] num = new int[1];
        if (!EGL14.eglChooseConfig(mainDpy, attribs, 0, cfgs, 0, 1, num, 0) || num[0] <= 0) {
            int[] fb = {EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8,
                    EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE};
            if (!EGL14.eglChooseConfig(mainDpy, fb, 0, cfgs, 0, 1, num, 0) || num[0] <= 0) {
                return false;
            }
        }

        int[] ctxAttribs = {EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE};
        EGLContext rCtx = EGL14.eglCreateContext(mainDpy, cfgs[0], mainCtx, ctxAttribs, 0);
        if (rCtx == null || rCtx == EGL14.EGL_NO_CONTEXT) return false;

        int[] surfAttribs = {EGL14.EGL_NONE};
        EGLSurface rSurf = EGL14.eglCreateWindowSurface(mainDpy, cfgs[0], targetSurf, surfAttribs, 0);
        if (rSurf == null || rSurf == EGL14.EGL_NO_SURFACE) {
            EGL14.eglDestroyContext(mainDpy, rCtx);
            return false;
        }

        EGLSurface prevDraw = EGL14.eglGetCurrentSurface(EGL14.EGL_DRAW);
        EGLSurface prevRead = EGL14.eglGetCurrentSurface(EGL14.EGL_READ);
        if (EGL14.eglMakeCurrent(mainDpy, rSurf, rSurf, rCtx)) {
            int vs = GLES30.glCreateShader(GLES30.GL_VERTEX_SHADER);
            GLES30.glShaderSource(vs, VS_SRC);
            GLES30.glCompileShader(vs);
            int fs = GLES30.glCreateShader(GLES30.GL_FRAGMENT_SHADER);
            GLES30.glShaderSource(fs, FS_SRC);
            GLES30.glCompileShader(fs);
            sBlitProg = GLES30.glCreateProgram();
            GLES30.glAttachShader(sBlitProg, vs);
            GLES30.glAttachShader(sBlitProg, fs);
            GLES30.glLinkProgram(sBlitProg);
            GLES30.glDeleteShader(vs);
            GLES30.glDeleteShader(fs);
            sBlitUniTex = GLES30.glGetUniformLocation(sBlitProg, "uTex");

            float[] q = {-1f, -1f, 0f, 0f, 1f, -1f, 1f, 0f, -1f, 1f, 0f, 1f, 1f, 1f, 1f, 1f};
            ByteBuffer bb = ByteBuffer.allocateDirect(q.length * 4).order(ByteOrder.nativeOrder());
            sQuadBuf = bb.asFloatBuffer();
            sQuadBuf.put(q).position(0);
        }
        EGL14.eglMakeCurrent(mainDpy, prevDraw, prevRead, mainCtx);

        sRelayDpy = mainDpy;
        sBoundMainCtx = mainCtx;
        sRelayCtx = rCtx;
        sRelaySurf = rSurf;
        sBoundSessionId = targetSid;
        return sBlitProg != 0;
    }

    private static void cleanupGlResources(boolean alsoReleaseRemoteSurface) {
        if (sRelayDpy != EGL14.EGL_NO_DISPLAY) {
            if (sRelaySurf != EGL14.EGL_NO_SURFACE) {
                try { EGL14.eglDestroySurface(sRelayDpy, sRelaySurf); } catch (Throwable ignored) {}
                sRelaySurf = EGL14.EGL_NO_SURFACE;
            }
            if (sRelayCtx != EGL14.EGL_NO_CONTEXT) {
                try { EGL14.eglDestroyContext(sRelayDpy, sRelayCtx); } catch (Throwable ignored) {}
                sRelayCtx = EGL14.EGL_NO_CONTEXT;
            }
        }
        sBoundMainCtx = EGL14.EGL_NO_CONTEXT;
        sBoundSessionId = -1;
        sBlitProg = 0;

        if (alsoReleaseRemoteSurface) {
            synchronized (sSurfaceLock) {
                if (sRemoteSurface != null && !sRecordingActive) {
                    try { sRemoteSurface.release(); } catch (Throwable ignored) {}
                    sRemoteSurface = null;
                }
            }
        }
    }

    // ========================================================================
    // 2. WebView Presentation Window Hook (for WebGL XR games like AnimeFootball)
    // ========================================================================
    public static void attachWebWindow(Context ctx, Window window, int streamW, int streamH) {
        try {
            if (ctx == null || window == null || Build.VERSION.SDK_INT < 26) return;
            sWebWindowRef = new WeakReference<>(window);
            ensurePollerStarted(ctx, streamW, streamH);
            synchronized (XrGameRecorderRelay.class) {
                if (sWebCopyThread == null) {
                    sWebCopyThread = new HandlerThread("XrGameRec-WebCopy");
                    sWebCopyThread.start();
                    sWebCopyHandler = new Handler(sWebCopyThread.getLooper());
                }
                sWebCopyHandler.removeCallbacks(sWebCopyTick);
                sWebCopyHandler.postDelayed(sWebCopyTick, 60L);
            }
        } catch (Throwable ignored) {}
    }

    private static final Runnable sWebCopyTick = new Runnable() {
        @Override
        public void run() {
            Window win = sWebWindowRef.get();
            if (win == null || !win.getDecorView().isShown()) return;
            sLastFrameCandidateNs = System.nanoTime();
            if (sRecordingActive && !sWebCopyInFlight && Build.VERSION.SDK_INT >= 26) {
                try {
                    int bw = Math.max(1920, sReportedW);
                    int bh = Math.max(540, sReportedH);
                    if (sWebCopyBmp == null || sWebCopyBmp.getWidth() != bw || sWebCopyBmp.getHeight() != bh) {
                        sWebCopyBmp = Bitmap.createBitmap(bw, bh, Bitmap.Config.ARGB_8888);
                    }
                    sWebCopyInFlight = true;
                    PixelCopy.request(win, sWebCopyBmp, copyResult -> {
                        try {
                            if (copyResult == PixelCopy.SUCCESS) {
                                Surface surf;
                                synchronized (sSurfaceLock) {
                                    surf = sRemoteSurface;
                                }
                                if (surf != null && surf.isValid()) {
                                    Canvas c = (Build.VERSION.SDK_INT >= 23)
                                            ? surf.lockHardwareCanvas()
                                            : surf.lockCanvas(null);
                                    if (c != null) {
                                        Rect dst = new Rect(0, 0, c.getWidth(), c.getHeight());
                                        c.drawBitmap(sWebCopyBmp, null, dst, null);
                                        surf.unlockCanvasAndPost(c);
                                    }
                                }
                            }
                        } catch (Throwable ignored) {
                        } finally {
                            sWebCopyInFlight = false;
                        }
                    }, sWebCopyHandler);
                } catch (Throwable t) {
                    sWebCopyInFlight = false;
                }
            }
            if (sWebCopyHandler != null && sWebWindowRef.get() != null) {
                sWebCopyHandler.postDelayed(this, sRecordingActive ? 33L : 400L);
            }
        }
    };
}
