package com.xreal.pikachuxr;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaDataSource;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaPlayer;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.ShortBuffer;
import java.util.Iterator;
import java.util.Locale;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Zero-Permission Direct XREAL USB-Audio Router & Low-Latency Software Mixer (`UsbDirectSoundPool`).
 *
 * Solves the Android / Samsung One UI 3D SBS audio hijack:
 *  - When XREAL glasses switch to 3840x1080@72Hz 3D mode, DisplayPort `TYPE_HDMI (0x400)` re-plugs ~3s
 *    AFTER `USB-Audio - XREAL Air 2 Ultra (TYPE_USB_HEADSET, 0x4000000)`.
 *  - System button touch clicks (`STREAM_SYSTEM` / `USAGE_ASSISTANCE_SONIFICATION`) stay audible, while
 *    default `USAGE_GAME` / `USAGE_MEDIA` streams get hijacked to silent `HDMI (0x400)` (and `SoundPool`
 *    has no `setPreferredDevice` API at all).
 *  - This router pins all `AudioTrack`s, `MediaPlayer`s, and a 48kHz stereo `UsbDirectSoundPool` mixer
 *    directly to XREAL's USB-Audio sink (or phone speaker if HDMI has no USB audio), and automatically
 *    re-pins on every USB/HDMI hotplug transition.
 */
public final class XrealAudioRouter {
    private static final String TAG = "XrealAudioRouter";

    private static final Object sInitLock = new Object();
    private static volatile Context sAppCtx;
    private static volatile AudioManager sAudioMgr;
    private static Handler sMainHandler;
    private static volatile boolean sCallbackRegistered = false;
    private static volatile boolean sAutoUnmutedOnce = false;

    private static final CopyOnWriteArrayList<WeakReference<AudioTrack>> sTracks = new CopyOnWriteArrayList<>();
    private static final CopyOnWriteArrayList<WeakReference<MediaPlayer>> sPlayers = new CopyOnWriteArrayList<>();

    private XrealAudioRouter() {}

    public static void init(Context ctx) {
        if (ctx == null) return;
        synchronized (sInitLock) {
            if (sAppCtx == null) {
                sAppCtx = (ctx.getApplicationContext() != null) ? ctx.getApplicationContext() : ctx;
            }
            if (sAudioMgr == null) {
                try {
                    sAudioMgr = (AudioManager) sAppCtx.getSystemService(Context.AUDIO_SERVICE);
                } catch (Throwable ignored) {}
            }
            if (sMainHandler == null) {
                sMainHandler = new Handler(Looper.getMainLooper());
            }
            if (!sCallbackRegistered && sAudioMgr != null && Build.VERSION.SDK_INT >= 23) {
                sCallbackRegistered = true;
                try {
                    sAudioMgr.registerAudioDeviceCallback(new AudioDeviceCallback() {
                        @Override
                        public void onAudioDevicesAdded(AudioDeviceInfo[] addedDevices) {
                            scheduleHotplugRebind();
                        }

                        @Override
                        public void onAudioDevicesRemoved(AudioDeviceInfo[] removedDevices) {
                            scheduleHotplugRebind();
                        }
                    }, sMainHandler);
                } catch (Throwable t) {
                    Log.w(TAG, "registerAudioDeviceCallback notice: " + t.getMessage());
                }
            }
        }
        ensureAudibleMusicStreamOnce();
    }

    private static void scheduleHotplugRebind() {
        rebindAllActiveStreams();
        Handler h = sMainHandler;
        if (h != null) {
            h.postDelayed(XrealAudioRouter::rebindAllActiveStreams, 180L);
            h.postDelayed(XrealAudioRouter::rebindAllActiveStreams, 650L);
            h.postDelayed(XrealAudioRouter::rebindAllActiveStreams, 1500L);
        }
    }

    private static void ensureAudibleMusicStreamOnce() {
        if (sAutoUnmutedOnce) return;
        AudioManager am = sAudioMgr;
        if (am == null) return;
        try {
            AudioDeviceInfo sink = resolvePreferredSink(sAppCtx);
            if (sink == null) return;
            sAutoUnmutedOnce = true;
            if (Build.VERSION.SDK_INT >= 23 && am.isStreamMute(AudioManager.STREAM_MUSIC)) {
                am.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_UNMUTE, 0);
            }
            int cur = am.getStreamVolume(AudioManager.STREAM_MUSIC);
            int max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
            if (cur == 0 && max > 2) {
                am.setStreamVolume(AudioManager.STREAM_MUSIC, Math.max(3, Math.round(max * 0.45f)), 0);
            }
        } catch (Throwable ignored) {}
    }

    public static AudioAttributes newGameAudioAttributes(int contentType) {
        AudioAttributes.Builder b = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME)
                .setContentType(contentType);
        if (Build.VERSION.SDK_INT >= 29) {
            b.setAllowedCapturePolicy(AudioAttributes.ALLOW_CAPTURE_BY_NONE);
        }
        return b.build();
    }

    public static AudioAttributes newMediaAudioAttributes(int contentType) {
        AudioAttributes.Builder b = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(contentType);
        if (Build.VERSION.SDK_INT >= 29) {
            b.setAllowedCapturePolicy(AudioAttributes.ALLOW_CAPTURE_BY_NONE);
        }
        return b.build();
    }

    public static AudioDeviceInfo resolvePreferredSink(Context ctx) {
        if (ctx != null && sAudioMgr == null) {
            try {
                Context app = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;
                sAudioMgr = (AudioManager) app.getSystemService(Context.AUDIO_SERVICE);
            } catch (Throwable ignored) {}
        }
        AudioManager am = sAudioMgr;
        if (am == null || Build.VERSION.SDK_INT < 23) return null;

        AudioDeviceInfo glassesUsb = null;
        AudioDeviceInfo genericUsb = null;
        AudioDeviceInfo speaker = null;
        boolean hasHdmi = false;
        boolean hasBtOrWired = false;

        try {
            AudioDeviceInfo[] outs = am.getDevices(AudioManager.GET_DEVICES_OUTPUTS);
            if (outs == null) return null;
            for (AudioDeviceInfo d : outs) {
                if (d == null || !d.isSink()) continue;
                int t = d.getType();
                if (t == AudioDeviceInfo.TYPE_USB_HEADSET
                        || t == AudioDeviceInfo.TYPE_USB_DEVICE
                        || t == AudioDeviceInfo.TYPE_USB_ACCESSORY) {
                    String prod = (d.getProductName() != null)
                            ? d.getProductName().toString().toLowerCase(Locale.US) : "";
                    if (prod.contains("xreal") || prod.contains("nreal") || prod.contains("air")
                            || prod.contains("ultra") || prod.contains("one")
                            || prod.contains("rokid") || prod.contains("viture")
                            || prod.contains("rayneo") || prod.contains("glass")) {
                        glassesUsb = d;
                    } else if (genericUsb == null) {
                        genericUsb = d;
                    }
                } else if (t == AudioDeviceInfo.TYPE_HDMI
                        || t == AudioDeviceInfo.TYPE_HDMI_ARC
                        || t == AudioDeviceInfo.TYPE_LINE_DIGITAL) {
                    hasHdmi = true;
                } else if (t == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER) {
                    speaker = d;
                } else if (t == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP
                        || t == AudioDeviceInfo.TYPE_WIRED_HEADPHONES
                        || t == AudioDeviceInfo.TYPE_WIRED_HEADSET
                        || (Build.VERSION.SDK_INT >= 31 && (t == AudioDeviceInfo.TYPE_BLE_HEADSET
                                || t == AudioDeviceInfo.TYPE_BLE_SPEAKER))) {
                    hasBtOrWired = true;
                }
            }
        } catch (Throwable ignored) {
            return null;
        }

        if (glassesUsb != null) {
            return glassesUsb;
        }
        if (hasHdmi && genericUsb != null) {
            return genericUsb;
        }
        if (hasHdmi && !hasBtOrWired && speaker != null) {
            return speaker;
        }
        return null;
    }

    public static void bindAudioTrack(Context ctx, AudioTrack track) {
        if (track == null) return;
        init(ctx);
        pruneDeadRefs();
        boolean exists = false;
        for (WeakReference<AudioTrack> ref : sTracks) {
            if (ref != null && ref.get() == track) { exists = true; break; }
        }
        if (!exists) sTracks.add(new WeakReference<>(track));
        applyPreferredToTrack(track, resolvePreferredSink(ctx != null ? ctx : sAppCtx));
    }

    public static void bindMediaPlayer(Context ctx, MediaPlayer mp) {
        if (mp == null) return;
        init(ctx);
        pruneDeadRefs();
        boolean exists = false;
        for (WeakReference<MediaPlayer> ref : sPlayers) {
            if (ref != null && ref.get() == mp) { exists = true; break; }
        }
        if (!exists) sPlayers.add(new WeakReference<>(mp));
        applyPreferredToPlayer(mp, resolvePreferredSink(ctx != null ? ctx : sAppCtx));
    }

    public static void rebindAllActiveStreams() {
        ensureAudibleMusicStreamOnce();
        AudioDeviceInfo sink = resolvePreferredSink(sAppCtx);
        for (Iterator<WeakReference<AudioTrack>> it = sTracks.iterator(); it.hasNext(); ) {
            WeakReference<AudioTrack> ref = it.next();
            AudioTrack t = (ref != null) ? ref.get() : null;
            if (t == null || t.getState() == AudioTrack.STATE_UNINITIALIZED) {
                sTracks.remove(ref);
            } else {
                applyPreferredToTrack(t, sink);
            }
        }
        for (Iterator<WeakReference<MediaPlayer>> it = sPlayers.iterator(); it.hasNext(); ) {
            WeakReference<MediaPlayer> ref = it.next();
            MediaPlayer mp = (ref != null) ? ref.get() : null;
            if (mp == null) {
                sPlayers.remove(ref);
            } else {
                applyPreferredToPlayer(mp, sink);
            }
        }
    }

    private static void pruneDeadRefs() {
        if (sTracks.size() > 24) {
            for (WeakReference<AudioTrack> ref : sTracks) {
                AudioTrack t = ref.get();
                if (t == null || t.getState() == AudioTrack.STATE_UNINITIALIZED) sTracks.remove(ref);
            }
        }
        if (sPlayers.size() > 12) {
            for (WeakReference<MediaPlayer> ref : sPlayers) {
                if (ref.get() == null) sPlayers.remove(ref);
            }
        }
    }

    private static void applyPreferredToTrack(AudioTrack track, AudioDeviceInfo sink) {
        if (Build.VERSION.SDK_INT < 23 || track == null) return;
        try {
            if (track.getState() != AudioTrack.STATE_UNINITIALIZED) {
                track.setPreferredDevice(sink);
            }
        } catch (Throwable ignored) {}
    }

    private static void applyPreferredToPlayer(MediaPlayer mp, AudioDeviceInfo sink) {
        if (Build.VERSION.SDK_INT < 28 || mp == null) return;
        try {
            mp.setPreferredDevice(sink);
        } catch (Throwable ignored) {}
    }

    // =========================================================================
    // Drop-in USB-Routed Software SoundPool (`UsbDirectSoundPool`)
    // Supports RIFF WAV (instant decode) & OGG/MP3 (MediaCodec RAM decode),
    // real-time 0.4x~2.5x linear-interpolated pitch, stereo pan & seamless loop!
    // =========================================================================
    public static final class UsbDirectSoundPool {
        public interface OnLoadCompleteListener {
            void onLoadComplete(UsbDirectSoundPool soundPool, int sampleId, int status);
        }

        private static final int MIX_SR = 48000;
        private static final int MIX_FRAMES = 480; // 10ms low-latency stereo frames @ 48kHz

        private static final class SampleClip {
            final short[] pcm;
            final int channels;
            final int sampleRate;
            final int frameCount;

            SampleClip(short[] pcm, int channels, int sampleRate) {
                this.pcm = pcm;
                this.channels = Math.max(1, channels);
                this.sampleRate = Math.max(8000, sampleRate);
                this.frameCount = pcm.length / this.channels;
            }
        }

        private static final class VoiceSlot {
            boolean active;
            boolean paused;
            int streamId;
            int priority;
            int loop; // -1 = infinite, 0 = one-shot, >0 = remaining loops
            SampleClip clip;
            double framePos;
            float curL, curR;
            float tgtL, tgtR;
            float rate;
            long startSeq;
        }

        private final Context mAppCtx;
        private final VoiceSlot[] mVoices;
        private final Object mMixLock = new Object();
        private final ConcurrentHashMap<Integer, SampleClip> mClips = new ConcurrentHashMap<>();
        private final AtomicInteger mNextSampleId = new AtomicInteger(1);
        private final AtomicInteger mNextStreamId = new AtomicInteger(1);
        private final Handler mCbHandler = new Handler(Looper.getMainLooper());
        private final ExecutorService mDecodePool = Executors.newFixedThreadPool(2, r -> {
            Thread t = new Thread(r, "XrealSfxDecoder");
            t.setDaemon(true);
            return t;
        });

        private volatile OnLoadCompleteListener mLoadListener;
        private volatile boolean mReleased = false;
        private long mVoiceSeqCounter = 1L;
        private Thread mMixerThread;

        public UsbDirectSoundPool(Context ctx, int maxStreams) {
            mAppCtx = (ctx != null && ctx.getApplicationContext() != null) ? ctx.getApplicationContext() : ctx;
            init(mAppCtx);
            int cap = Math.max(4, Math.min(32, maxStreams));
            mVoices = new VoiceSlot[cap];
            for (int i = 0; i < cap; i++) {
                mVoices[i] = new VoiceSlot();
            }
            startMixerThread();
        }

        public void setOnLoadCompleteListener(OnLoadCompleteListener listener) {
            mLoadListener = listener;
        }

        public int load(AssetFileDescriptor afd, int priority) {
            if (afd == null || mReleased) return 0;
            final int sampleId = mNextSampleId.getAndIncrement();
            final byte[] rawBytes;
            try (InputStream is = afd.createInputStream()) {
                long declLen = afd.getLength();
                int initCap = (declLen > 0 && declLen < 8 * 1024 * 1024) ? (int) declLen : 32768;
                ByteArrayOutputStream bos = new ByteArrayOutputStream(initCap);
                byte[] buf = new byte[16384];
                long remaining = (declLen >= 0) ? declLen : Long.MAX_VALUE;
                while (remaining > 0) {
                    int toRead = (int) Math.min(buf.length, remaining);
                    int n = is.read(buf, 0, toRead);
                    if (n <= 0) break;
                    bos.write(buf, 0, n);
                    if (declLen >= 0) remaining -= n;
                }
                rawBytes = bos.toByteArray();
            } catch (Throwable t) {
                Log.w(TAG, "Failed reading SFX AFD: " + t.getMessage());
                notifyLoadAsync(sampleId, -1);
                return sampleId;
            }

            // Fast path for RIFF PCM WAV; async MediaCodec path for OGG/MP3
            if (isRiffWave(rawBytes)) {
                SampleClip wavClip = parseWavPcm(rawBytes);
                if (wavClip != null && wavClip.frameCount > 0) {
                    mClips.put(sampleId, wavClip);
                    notifyLoadAsync(sampleId, 0);
                    return sampleId;
                }
            }

            mDecodePool.execute(() -> {
                if (mReleased) return;
                SampleClip decoded = decodeCompressedBytes(rawBytes);
                if (decoded != null && decoded.frameCount > 0) {
                    mClips.put(sampleId, decoded);
                    notifyLoadAsync(sampleId, 0);
                } else {
                    notifyLoadAsync(sampleId, -1);
                }
            });
            return sampleId;
        }

        private void notifyLoadAsync(final int sampleId, final int status) {
            // Always dispatch asynchronously on Main Looper so caller's `sSoundIds[i] = pool.load(...)`
            // assignment has completed BEFORE `onLoadComplete` inspects `sSoundIds[i]`!
            mCbHandler.post(() -> {
                OnLoadCompleteListener l = mLoadListener;
                if (l != null && !mReleased) {
                    l.onLoadComplete(UsbDirectSoundPool.this, sampleId, status);
                }
            });
        }

        public int play(int soundId, float leftVolume, float rightVolume, int priority, int loop, float rate) {
            if (mReleased || soundId <= 0) return 0;
            SampleClip clip = mClips.get(soundId);
            if (clip == null || clip.frameCount <= 0) return 0;

            float safeL = clamp(leftVolume, 0f, 1.5f);
            float safeR = clamp(rightVolume, 0f, 1.5f);
            float safeRate = clamp(rate, 0.40f, 2.50f);
            int streamId = mNextStreamId.getAndIncrement();
            if (streamId <= 0) {
                mNextStreamId.set(2);
                streamId = 1;
            }

            synchronized (mMixLock) {
                VoiceSlot target = null;
                for (VoiceSlot v : mVoices) {
                    if (!v.active) {
                        target = v;
                        break;
                    }
                }
                if (target == null) {
                    // Steal lowest-priority non-looping oldest voice
                    VoiceSlot cand = mVoices[0];
                    for (int i = 1; i < mVoices.length; i++) {
                        VoiceSlot v = mVoices[i];
                        boolean candLoop = (cand.loop < 0);
                        boolean vLoop = (v.loop < 0);
                        if (candLoop && !vLoop) {
                            cand = v;
                        } else if (candLoop == vLoop) {
                            if (v.priority < cand.priority
                                    || (v.priority == cand.priority && v.startSeq < cand.startSeq)) {
                                cand = v;
                            }
                        }
                    }
                    target = cand;
                }

                target.active = true;
                target.paused = false;
                target.streamId = streamId;
                target.priority = priority;
                target.loop = loop;
                target.clip = clip;
                target.framePos = 0.0;
                target.curL = safeL;
                target.curR = safeR;
                target.tgtL = safeL;
                target.tgtR = safeR;
                target.rate = safeRate;
                target.startSeq = mVoiceSeqCounter++;
                mMixLock.notifyAll();
            }
            return streamId;
        }

        public void pause(int streamId) {
            if (streamId <= 0) return;
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    if (v.active && v.streamId == streamId) {
                        v.paused = true;
                        break;
                    }
                }
            }
        }

        public void resume(int streamId) {
            if (streamId <= 0) return;
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    if (v.active && v.streamId == streamId) {
                        v.paused = false;
                        mMixLock.notifyAll();
                        break;
                    }
                }
            }
        }

        public void stop(int streamId) {
            if (streamId <= 0) return;
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    if (v.active && v.streamId == streamId) {
                        v.active = false;
                        v.clip = null;
                        break;
                    }
                }
            }
        }

        public void setVolume(int streamId, float leftVolume, float rightVolume) {
            if (streamId <= 0) return;
            float safeL = clamp(leftVolume, 0f, 1.5f);
            float safeR = clamp(rightVolume, 0f, 1.5f);
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    if (v.active && v.streamId == streamId) {
                        v.tgtL = safeL;
                        v.tgtR = safeR;
                        break;
                    }
                }
            }
        }

        public void setRate(int streamId, float rate) {
            if (streamId <= 0) return;
            float safeRate = clamp(rate, 0.40f, 2.50f);
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    if (v.active && v.streamId == streamId) {
                        v.rate = safeRate;
                        break;
                    }
                }
            }
        }

        public void release() {
            mReleased = true;
            synchronized (mMixLock) {
                for (VoiceSlot v : mVoices) {
                    v.active = false;
                    v.clip = null;
                }
                mMixLock.notifyAll();
            }
            mDecodePool.shutdownNow();
            mClips.clear();
        }

        private void startMixerThread() {
            mMixerThread = new Thread(this::runMixerLoop, "XrealUsbSfxMixer");
            mMixerThread.setDaemon(true);
            mMixerThread.start();
        }

        private void runMixerLoop() {
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
            } catch (Throwable ignored) {}

            int minBuf = AudioTrack.getMinBufferSize(
                    MIX_SR, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            int bufBytes = Math.max(minBuf, MIX_FRAMES * 4 * 3);

            AudioTrack track;
            try {
                AudioTrack.Builder tb = new AudioTrack.Builder()
                        .setAudioAttributes(newGameAudioAttributes(AudioAttributes.CONTENT_TYPE_SONIFICATION))
                        .setAudioFormat(new AudioFormat.Builder()
                                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                                .setSampleRate(MIX_SR)
                                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                                .build())
                        .setBufferSizeInBytes(bufBytes)
                        .setTransferMode(AudioTrack.MODE_STREAM);
                if (Build.VERSION.SDK_INT >= 26) {
                    tb.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY);
                }
                track = tb.build();
                if (track.getState() != AudioTrack.STATE_INITIALIZED) {
                    track.release();
                    return;
                }
                bindAudioTrack(mAppCtx, track);
            } catch (Throwable t) {
                Log.e(TAG, "UsbDirectSoundPool AudioTrack init error: " + t.getMessage());
                return;
            }

            final float[] mixL = new float[MIX_FRAMES];
            final float[] mixR = new float[MIX_FRAMES];
            final short[] outPcm = new short[MIX_FRAMES * 2];
            boolean playing = false;
            int idleChunks = 0;

            try {
                while (!mReleased) {
                    boolean hasAudibleVoice = false;
                    for (int i = 0; i < MIX_FRAMES; i++) {
                        mixL[i] = 0f;
                        mixR[i] = 0f;
                    }

                    synchronized (mMixLock) {
                        for (VoiceSlot v : mVoices) {
                            if (!v.active || v.paused || v.clip == null) continue;
                            if (v.tgtL < 1e-4f && v.tgtR < 1e-4f && v.curL < 1e-4f && v.curR < 1e-4f && v.loop < 0) {
                                // Muted continuous loop: advance phase cheaply without burning inner DSP
                                double step = ((double) v.clip.sampleRate / MIX_SR) * v.rate;
                                v.framePos = (v.framePos + step * MIX_FRAMES) % v.clip.frameCount;
                                continue;
                            }
                            hasAudibleVoice = true;
                            SampleClip c = v.clip;
                            final short[] src = c.pcm;
                            final int nFrames = c.frameCount;
                            final int ch = c.channels;
                            final double step = ((double) c.sampleRate / MIX_SR) * v.rate;
                            double pos = v.framePos;
                            float gL = v.curL;
                            float gR = v.curR;
                            final float slewL = (v.tgtL - gL) * (1.0f / 64.0f);
                            final float slewR = (v.tgtR - gR) * (1.0f / 64.0f);

                            for (int f = 0; f < MIX_FRAMES; f++) {
                                if (f < 64) {
                                    gL += slewL;
                                    gR += slewR;
                                } else {
                                    gL = v.tgtL;
                                    gR = v.tgtR;
                                }
                                int i0 = (int) pos;
                                if (i0 >= nFrames) {
                                    if (v.loop < 0) {
                                        pos %= nFrames;
                                        i0 = (int) pos;
                                    } else if (v.loop > 0) {
                                        v.loop--;
                                        pos %= nFrames;
                                        i0 = (int) pos;
                                    } else {
                                        v.active = false;
                                        v.clip = null;
                                        break;
                                    }
                                }
                                float frac = (float) (pos - i0);
                                int i1 = i0 + 1;
                                if (i1 >= nFrames) {
                                    i1 = (v.loop != 0) ? 0 : (nFrames - 1);
                                }
                                if (ch == 1) {
                                    float s = src[i0] + (src[i1] - src[i0]) * frac;
                                    mixL[f] += s * gL;
                                    mixR[f] += s * gR;
                                } else {
                                    int b0 = i0 * ch;
                                    int b1 = i1 * ch;
                                    float sL = src[b0] + (src[b1] - src[b0]) * frac;
                                    float sR = src[b0 + 1] + (src[b1 + 1] - src[b0 + 1]) * frac;
                                    mixL[f] += sL * gL;
                                    mixR[f] += sR * gR;
                                }
                                pos += step;
                            }
                            v.framePos = pos;
                            v.curL = gL;
                            v.curR = gR;
                        }

                        if (!hasAudibleVoice) {
                            idleChunks++;
                            if (idleChunks > 16) {
                                if (playing) {
                                    try { track.pause(); track.flush(); } catch (Throwable ignored) {}
                                    playing = false;
                                }
                                try {
                                    mMixLock.wait(250L);
                                } catch (InterruptedException ignored) {}
                                continue;
                            }
                        } else {
                            idleChunks = 0;
                        }
                    }

                    if (!playing) {
                        try {
                            applyPreferredToTrack(track, resolvePreferredSink(mAppCtx));
                            track.play();
                            playing = true;
                        } catch (Throwable ignored) {}
                    }

                    for (int f = 0; f < MIX_FRAMES; f++) {
                        outPcm[f * 2] = softClipToShort(mixL[f]);
                        outPcm[f * 2 + 1] = softClipToShort(mixR[f]);
                    }
                    track.write(outPcm, 0, outPcm.length);
                }
            } finally {
                try { track.pause(); } catch (Throwable ignored) {}
                try { track.flush(); } catch (Throwable ignored) {}
                try { track.release(); } catch (Throwable ignored) {}
            }
        }

        private static short softClipToShort(float x) {
            if (x > 26000f) {
                float over = (x - 26000f) / 14000f;
                x = 26000f + 6700f * (over / (1f + over));
            } else if (x < -26000f) {
                float over = (-x - 26000f) / 14000f;
                x = -26000f - 6700f * (over / (1f + over));
            }
            int iv = Math.round(x);
            if (iv > 32767) return 32767;
            if (iv < -32768) return -32768;
            return (short) iv;
        }

        private static boolean isRiffWave(byte[] b) {
            return b != null && b.length >= 44
                    && b[0] == 'R' && b[1] == 'I' && b[2] == 'F' && b[3] == 'F'
                    && b[8] == 'W' && b[9] == 'A' && b[10] == 'V' && b[11] == 'E';
        }

        private static SampleClip parseWavPcm(byte[] b) {
            try {
                ByteBuffer bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
                int pos = 12;
                int audioFmt = 1;
                int channels = 1;
                int sampleRate = 24000;
                int bitsPerSample = 16;
                int dataOffset = -1;
                int dataSize = 0;

                while (pos + 8 <= b.length) {
                    int id = bb.getInt(pos);
                    int sz = bb.getInt(pos + 4);
                    pos += 8;
                    if (sz < 0 || pos + sz > b.length) {
                        sz = Math.max(0, b.length - pos);
                    }
                    if (id == 0x20746d66 && sz >= 16) { // "fmt "
                        audioFmt = bb.getShort(pos) & 0xFFFF;
                        channels = Math.max(1, bb.getShort(pos + 2) & 0xFFFF);
                        sampleRate = bb.getInt(pos + 4);
                        bitsPerSample = bb.getShort(pos + 14) & 0xFFFF;
                    } else if (id == 0x61746164) { // "data"
                        dataOffset = pos;
                        dataSize = sz;
                        break;
                    }
                    pos += sz + (sz & 1);
                }

                if (dataOffset < 0 || dataSize <= 0) return null;
                int outCh = Math.min(2, channels);
                if (audioFmt == 1 && bitsPerSample == 16) {
                    int totalSrcSamples = dataSize / 2;
                    int frames = totalSrcSamples / channels;
                    short[] pcm = new short[frames * outCh];
                    bb.position(dataOffset);
                    ShortBuffer sb = bb.slice().order(ByteOrder.LITTLE_ENDIAN).asShortBuffer();
                    if (channels == outCh) {
                        sb.get(pcm, 0, pcm.length);
                    } else {
                        for (int f = 0; f < frames; f++) {
                            pcm[f * 2] = sb.get(f * channels);
                            pcm[f * 2 + 1] = sb.get(f * channels + 1);
                        }
                    }
                    return new SampleClip(pcm, outCh, sampleRate);
                } else if (audioFmt == 3 && bitsPerSample == 32) {
                    int totalSrcSamples = dataSize / 4;
                    int frames = totalSrcSamples / channels;
                    short[] pcm = new short[frames * outCh];
                    bb.position(dataOffset);
                    FloatBuffer fb = bb.slice().order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer();
                    for (int f = 0; f < frames; f++) {
                        for (int c = 0; c < outCh; c++) {
                            int iv = Math.round(fb.get(f * channels + c) * 32767f);
                            pcm[f * outCh + c] = (short) Math.max(-32768, Math.min(32767, iv));
                        }
                    }
                    return new SampleClip(pcm, outCh, sampleRate);
                }
            } catch (Throwable ignored) {}
            return null;
        }

        private static SampleClip decodeCompressedBytes(final byte[] rawBytes) {
            if (rawBytes == null || rawBytes.length < 16 || Build.VERSION.SDK_INT < 23) return null;
            MediaExtractor extractor = new MediaExtractor();
            MediaCodec codec = null;
            try {
                extractor.setDataSource(new MediaDataSource() {
                    @Override
                    public int readAt(long position, byte[] buffer, int offset, int size) {
                        if (position >= rawBytes.length) return -1;
                        int avail = (int) Math.min(size, rawBytes.length - position);
                        System.arraycopy(rawBytes, (int) position, buffer, offset, avail);
                        return avail;
                    }

                    @Override
                    public long getSize() {
                        return rawBytes.length;
                    }

                    @Override
                    public void close() {}
                });

                int trackIdx = -1;
                MediaFormat fmt = null;
                String mime = null;
                for (int i = 0; i < extractor.getTrackCount(); i++) {
                    MediaFormat f = extractor.getTrackFormat(i);
                    String m = f.getString(MediaFormat.KEY_MIME);
                    if (m != null && m.startsWith("audio/")) {
                        trackIdx = i;
                        fmt = f;
                        mime = m;
                        break;
                    }
                }
                if (trackIdx < 0 || fmt == null || mime == null) return null;
                extractor.selectTrack(trackIdx);

                int sr = fmt.containsKey(MediaFormat.KEY_SAMPLE_RATE) ? fmt.getInteger(MediaFormat.KEY_SAMPLE_RATE) : 44100;
                int ch = fmt.containsKey(MediaFormat.KEY_CHANNEL_COUNT) ? fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT) : 1;
                int pcmEnc = AudioFormat.ENCODING_PCM_16BIT;
                if (Build.VERSION.SDK_INT >= 24) {
                    fmt.setInteger(MediaFormat.KEY_PCM_ENCODING, AudioFormat.ENCODING_PCM_16BIT);
                }

                codec = MediaCodec.createDecoderByType(mime);
                codec.configure(fmt, null, null, 0);
                codec.start();

                ByteArrayOutputStream pcmBytes = new ByteArrayOutputStream(65536);
                MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                boolean inEos = false;
                boolean outEos = false;
                int guardLoops = 0;

                while (!outEos && guardLoops++ < 4000) {
                    if (!inEos) {
                        int inIdx = codec.dequeueInputBuffer(5000L);
                        if (inIdx >= 0) {
                            ByteBuffer inBuf = codec.getInputBuffer(inIdx);
                            if (inBuf != null) {
                                inBuf.clear();
                                int sz = extractor.readSampleData(inBuf, 0);
                                if (sz < 0) {
                                    codec.queueInputBuffer(inIdx, 0, 0, 0L, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                                    inEos = true;
                                } else {
                                    codec.queueInputBuffer(inIdx, 0, sz, Math.max(0L, extractor.getSampleTime()), 0);
                                    extractor.advance();
                                }
                            }
                        }
                    }

                    int outIdx = codec.dequeueOutputBuffer(info, 5000L);
                    if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        MediaFormat of = codec.getOutputFormat();
                        if (of.containsKey(MediaFormat.KEY_SAMPLE_RATE)) sr = of.getInteger(MediaFormat.KEY_SAMPLE_RATE);
                        if (of.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) ch = of.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                        if (Build.VERSION.SDK_INT >= 24 && of.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
                            pcmEnc = of.getInteger(MediaFormat.KEY_PCM_ENCODING);
                        }
                    } else if (outIdx >= 0) {
                        if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                            outEos = true;
                        }
                        ByteBuffer outBuf = codec.getOutputBuffer(outIdx);
                        if (outBuf != null && info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                            outBuf.position(info.offset);
                            outBuf.limit(info.offset + info.size);
                            outBuf.order(ByteOrder.nativeOrder());
                            if (pcmEnc == AudioFormat.ENCODING_PCM_FLOAT) {
                                FloatBuffer fb = outBuf.asFloatBuffer();
                                int n = fb.remaining();
                                byte[] tmp = new byte[n * 2];
                                ByteBuffer tb = ByteBuffer.wrap(tmp).order(ByteOrder.LITTLE_ENDIAN);
                                for (int i = 0; i < n; i++) {
                                    int iv = Math.round(fb.get(i) * 32767f);
                                    tb.putShort((short) Math.max(-32768, Math.min(32767, iv)));
                                }
                                pcmBytes.write(tmp, 0, tmp.length);
                            } else {
                                byte[] tmp = new byte[info.size];
                                outBuf.get(tmp);
                                pcmBytes.write(tmp, 0, tmp.length);
                            }
                        }
                        codec.releaseOutputBuffer(outIdx, false);
                    }
                }

                byte[] all = pcmBytes.toByteArray();
                int totalShorts = all.length / 2;
                int outCh = Math.min(2, Math.max(1, ch));
                int frames = totalShorts / Math.max(1, ch);
                short[] shorts = new short[frames * outCh];
                ShortBuffer sb = ByteBuffer.wrap(all).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer();
                if (ch == outCh) {
                    sb.get(shorts, 0, shorts.length);
                } else {
                    for (int f = 0; f < frames; f++) {
                        shorts[f * 2] = sb.get(f * ch);
                        shorts[f * 2 + 1] = sb.get(f * ch + 1);
                    }
                }
                return new SampleClip(shorts, outCh, sr);
            } catch (Throwable t) {
                Log.w(TAG, "decodeCompressedBytes notice: " + t.getMessage());
                return null;
            } finally {
                if (codec != null) {
                    try { codec.stop(); } catch (Throwable ignored) {}
                    try { codec.release(); } catch (Throwable ignored) {}
                }
                try { extractor.release(); } catch (Throwable ignored) {}
            }
        }

        private static float clamp(float v, float lo, float hi) {
            return v < lo ? lo : (v > hi ? hi : v);
        }
    }
}
