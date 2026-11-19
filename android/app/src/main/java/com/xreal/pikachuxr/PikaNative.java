package com.xreal.pikachuxr;

import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetFileDescriptor;
import com.xreal.sparrow.util.ServerNameHelper;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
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
import java.util.Map;
import java.util.Random;
import java.util.Set;

/**
 * Native OpenGL ES 3.0 + NRSDK 6DoF & Bare-Hand Skeletal Character Engine Bridge.
 * Package: com.xreal.pikachuxr (100% isolated & coexists with com.xreal.starhandxr & com.xreal.solarorb)
 */
public final class PikaNative {
    private static final String TAG = "PikachuXR";

    private static volatile boolean sDspEnvInjected = false;
    private static volatile boolean sLoaded = false;
    private static volatile String sNebulaLibDir = "";
    private static volatile String sNebulaStageDir = "";
    private static volatile String sLastServiceParams = "";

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
                        "com.xreal.evapro.nebula",
                        "ai.nreal.evapro.nebula",
                        "ai.nreal.nebula.universal",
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
        } catch (Throwable t) {
            Log.e(TAG, "Failed to load libpikachu_mr.so", t);
        }
        return sLoaded;
    }

    public static boolean isLoaded() {
        return sLoaded;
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
        }
        PikaGlassActivity activeGlass = PikaGlassActivity.getActiveInstance();
        Context sessionCtx = (activeGlass != null) ? activeGlass : context;
        sActiveSessionCtxRef = new WeakReference<>(sessionCtx);
        sSessionLoopWanted = true;
        final int gen = ++sSessionGeneration;
        final String sp = getServiceParamsCached();
        nativePrepareSession(sp);

        Handler h = getSessionHandler();
        h.removeCallbacksAndMessages(null);
        scheduleSessionAttempt(h, gen, 0, 0L);
    }

    private static void scheduleSessionAttempt(final Handler h, final int gen, final int attempt, long delayMs) {
        h.postDelayed(() -> {
            if (!sSessionLoopWanted || gen != sSessionGeneration || !sLoaded) return;
            PikaGlassActivity activeGlass = PikaGlassActivity.getActiveInstance();
            Context ctx = (activeGlass != null) ? activeGlass : sActiveSessionCtxRef.get();
            if (ctx == null) return;
            if (attempt == 2 && !getServiceParamsCached().isEmpty()) {
                Log.i(TAG, "Clearing stale service_params on attempt 2 for standalone Nebula Acceptor attach");
                setServiceParamsCached("");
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

    // ========================================================================
    // JNI Declarations (Implemented in pikachu_mr.cpp)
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
    public static native String nativeGetStatusText();
    public static native void nativeStopSession();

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
        "🔥 强敌来袭！喷火龙降临！手势点击技能卡 或 喊「皮卡丘，使用十万伏特！」",
        "⚡ 皮卡丘使出【十万伏特】！漫天雷霆轰击喷火龙 · 效果绝佳！！",
        "💨 皮卡丘使出【电光一闪】！Z字白金残影极速冲撞喷火龙！",
        "🗡️ 皮卡丘使出【铁尾】！金属银光空翻重劈喷火龙！",
        "🌐 皮卡丘使出【电球】！超高压电浆球轰中喷火龙 · 效果绝佳！！",
        "💥 语音奥义！皮卡丘使出【伏特攻击】！全身雷光猛撞 · 效果绝佳！！",
        "🔥 喷火龙使出【喷射火焰】！炽热烈焰洪流席卷全场！",
        "🔥 喷火龙使出【大字爆炎】！立体「大」字烈火焚烧袭来！",
        "🐉 喷火龙使出【龙之爪】！翠绿龙焰利爪俯冲撕裂！",
        "🌪️ 喷火龙使出【空气斩】！双翼掀起锋利苍白风刃！",
        "🏆 对战胜利！皮卡丘击败了喷火龙！点击【再战一场】可挑战闪光黑喷火龙！",
        "😵 皮卡丘体力耗尽… 点击【再战一场】或喊「再来一局」立即满血重战！",
        "🤔 默契歪头模仿 · 你歪头看皮卡丘，它也好奇歪着小脑袋学你~ Pi…ka？",
        "☝️ 已锁定你的指挥指尖！现在手指绕一圈，指挥皮卡丘【360°后空翻】！",
        "🤸 训犬指令达成！指尖绕圈指挥 → 皮卡丘漂亮完成【360°后空翻】！",
        "🐾 乖巧握手 / 换手！皮卡丘端正坐好把小肉垫搭进你手心里啦~ Pika-pi！",
        "🐶 训犬手势【坐下！】 · 皮卡丘收腿端正坐好，竖耳摇尾乖乖等指令！",
        "🐶 训犬手势【趴下！】 · 皮卡丘顺从四肢贴地趴好（再压手一次可指挥打滚！）",
        "🔄 训犬连招【打滚！】 · 皮卡丘在地上开心 360° 翻滚一圈起身欢呼！",
        "🐾 训犬手势【过来！】 · 皮卡丘四足飞奔跑到你面前乖巧坐好啦！"
    };

    private static final String[] WRIST_LABELS = new String[]{
        "🤲上掌心",
        "🍓喂食物",
        "🎾丢球玩",
        "🏠/🎯模式"
    };

    private static final String[] MODEL_ASSET_FILES = new String[]{
        "models/pikachu_m.pkmr",    // 0: Male Pikachu (48 bones)
        "models/pikachu_f.pkmr",    // 1: Female Heart-Tail Pikachu (48 bones)
        "models/spirit_beast.pkmr", // 2: Auto-Rigged Non-Humanoid Creature (37 bones)
        "models/charizard.pkmr"     // 3: Auto-Rigged Enemy Boss Charizard (37 dragon bones)
    };

    private static final String[] CHAR_TEX_FILES = new String[]{
        "textures/pika_body.png",           // 0
        "textures/pika_cheek.png",          // 1
        "textures/pika_mouth.png",          // 2
        "textures/pika_eye.png",            // 3
        "textures/pika_body_nor.png",       // 4
        "textures/shiny_body.png",          // 5
        "textures/shiny_cheek.png",         // 6
        "textures/shiny_mouth.png",         // 7
        "textures/shiny_eye.png",           // 8
        "textures/spirit_body.png",         // 9
        "textures/charizard_body_a.png",    // 10: Normal Orange Charizard BodyA
        "textures/charizard_body_b.png",    // 11: Normal Orange Charizard BodyB (Wings/Head)
        "textures/charizard_eye.png",       // 12: Normal Orange Charizard 4-Row Eye Atlas
        "textures/charizard_shiny_a.png",   // 13: Shiny Black Charizard BodyA
        "textures/charizard_shiny_b.png",   // 14: Shiny Black Charizard BodyB
        "textures/charizard_shiny_eye.png"  // 15: Shiny Black Charizard 4-Row Eye Atlas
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
        for (int i = 0; i < ACTION_CARDS.length; i++) {
            Bitmap bmp = createInfoCardBitmap(ACTION_CARDS[i][0], ACTION_CARDS[i][1], ACTION_CARDS[i][2]);
            nativeUploadTexture(0, i, bmp);
            bmp.recycle();
        }

        // 3. Upload 12 Top Spatial Control Buttons (category 1)
        for (int b = 0; b < SPATIAL_BUTTON_LABELS.length; b++) {
            Bitmap bmp = createButtonBitmap(SPATIAL_BUTTON_LABELS[b], b);
            nativeUploadTexture(1, b, bmp);
            bmp.recycle();
        }

        // 4. Upload 16 Live Touch & Bare-Hand Gesture Banners (category 2)
        for (int g = 0; g < GESTURE_BANNERS.length; g++) {
            Bitmap bmp = createGestureBannerBitmap(GESTURE_BANNERS[g], g);
            nativeUploadTexture(2, g, bmp);
            bmp.recycle();
        }

        // 5. Upload 4 Left-Palm Wrist Menu Pills (category 3)
        for (int w = 0; w < WRIST_LABELS.length; w++) {
            Bitmap bmp = createWristMenuBitmap(WRIST_LABELS[w], w);
            nativeUploadTexture(3, w, bmp);
            bmp.recycle();
        }

        // 6. Upload Character Skin & Expression Atlas Textures (category 4)
        if (ctx != null) {
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inScaled = false;
            opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
            for (int t = 0; t < CHAR_TEX_FILES.length; t++) {
                try (InputStream is = ctx.getAssets().open(CHAR_TEX_FILES[t])) {
                    Bitmap bmp = BitmapFactory.decodeStream(is, null, opts);
                    if (bmp != null) {
                        if (bmp.getConfig() != Bitmap.Config.ARGB_8888) {
                            Bitmap conv = bmp.copy(Bitmap.Config.ARGB_8888, false);
                            bmp.recycle();
                            bmp = conv;
                        }
                        if (bmp != null) {
                            nativeUploadTexture(4, t, bmp);
                            bmp.recycle();
                        }
                    }
                } catch (Throwable err) {
                    Log.w(TAG, "Character texture load notice (" + CHAR_TEX_FILES[t] + "): " + err.getMessage());
                }
            }
        }

        // 7. Upload 2 Top Crystal Triangle Toggle Gems (category 5: 0 = ▼, 1 = ▲)
        for (int t = 0; t < 2; t++) {
            Bitmap tbmp = createToggleTriBitmap(t == 1);
            nativeUploadTexture(5, t, tbmp);
            tbmp.recycle();
        }

        // 8. Upload 15 Pokémon Battle 3D Move Cards, Nameplates & Voice Queue Pills (category 6)
        String[][] battleCards = new String[][]{
            {"⚡ 十万伏特", "电系 · 威力95 · 效果绝佳!", "#FFE042", "#3A2B08"},
            {"💨 电光一闪", "一般 · 威力65 · Z字疾冲!", "#8CF0FF", "#0E2A38"},
            {"🗡️ 铁尾",     "钢系 · 威力100 · 空翻重劈!", "#D8E4F8", "#202636"},
            {"🌐 电球",     "电系 · 威力85 · 效果绝佳!", "#FFB838", "#36200A"},
            {"🔄 再战一场", "满血重战 / 挑战闪光喷火龙", "#52FA9E", "#103322"},
            {"🏳️ 退出对战", "返回日常陪伴", "#FF8FA8", "#321420"}
        };
        for (int bc = 0; bc < battleCards.length; bc++) {
            Bitmap bbmp = createBattleMoveCardBitmap(battleCards[bc][0], battleCards[bc][1],
                                                     battleCards[bc][2], battleCards[bc][3]);
            nativeUploadTexture(6, bc, bbmp);
            bbmp.recycle();
        }

        String[][] nameplates = new String[][]{
            {"⚡ 皮卡丘  Lv.50",        "#FFE047", "#261E0C"},
            {"🔥 喷火龙  Lv.52",        "#FF7B38", "#2E150A"},
            {"✨ 闪光黑喷火龙  Lv.58",  "#FF5268", "#1E1428"}
        };
        for (int np = 0; np < nameplates.length; np++) {
            Bitmap nbmp = createBattleNameplateBitmap(nameplates[np][0], nameplates[np][1], nameplates[np][2]);
            nativeUploadTexture(6, 6 + np, nbmp);
            nbmp.recycle();
        }

        String[] voiceBadges = new String[]{
            "🎙️ 语音就绪：喊「皮卡丘，使用十万伏特 / 电光一闪 / 铁尾 / 电球」",
            "🎙️ 下一回合已语音锁定：【⚡ 十万伏特】！",
            "🎙️ 下一回合已语音锁定：【💨 电光一闪】！",
            "🎙️ 下一回合已语音锁定：【🗡️ 铁尾】！",
            "🎙️ 下一回合已语音锁定：【🌐 电球】！",
            "🎙️ 下一回合已语音锁定：【💥 伏特攻击】！"
        };
        for (int vb = 0; vb < voiceBadges.length; vb++) {
            Bitmap vbmp = createGestureBannerBitmap(voiceBadges[vb], vb > 0 ? 2 : 0);
            nativeUploadTexture(6, 9 + vb, vbmp);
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
        p.setColor(Color.WHITE);
        c.drawText(title, w * 0.5f, 88f, p);

        p.setTextSize(32f);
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
        p.setColor(Color.rgb(255, 244, 178));
        c.drawText(title, 44f, 96f, p);

        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        p.setTextSize(37f);
        p.setColor(Color.rgb(255, 198, 92));
        c.drawText(meta, 44f, 178f, p);

        p.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.NORMAL));
        p.setTextSize(31f);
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

    private static SoundPool sVoicePool;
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
        getAudioWorkerHandler().post(() -> initVoiceSoundPool(appCtx));
    }

    public static synchronized void initVoiceSoundPool(Context ctx) {
        if (sVoicePoolInitialized || ctx == null) return;
        try {
            Context appCtx = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;
            AudioAttributes attrs = new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build();
            sVoicePool = new SoundPool.Builder()
                    .setMaxStreams(4)
                    .setAudioAttributes(attrs)
                    .build();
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
                    long dur = (type == 9) ? 85L : ((type == 3) ? 26L : (type == 6 ? 70L : (type == 2 ? 24L : 18L)));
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
        if (curForm != 3 && sVoicePool != null) {
            int clipIdx = selectPikachuVoiceClip(type, arg);
            if (clipIdx >= 0 && clipIdx < sVoiceSoundIds.length && sVoiceSoundIds[clipIdx] != 0 && sVoiceReady[clipIdx]) {
                boolean allowInterrupt = (type == 6) ||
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

        boolean needLayeredElectricOrUi = (!playedRealVoice) || (type == 3) || (type == 6) || (type == 7);
        if (!needLayeredElectricOrUi) return;

        // 3. Zero-Thread-Spawn Cached SynthSFX Playback on PikaAudioWorker!
        playCachedSynthSfxOnWorker(type, arg, playedRealVoice);
    }

    private static void playCachedSynthSfxOnWorker(int type, int arg, boolean voiceLayered) {
        try {
            final int sampleRate = 24000;
            int normArg = (type == 7) ? (arg & 7) : ((type == 9) ? (arg & 7) : (arg % 8));
            int cacheKey = ((voiceLayered ? 1 : 0) << 16) | ((type & 0xFF) << 8) | (normArg & 0xFF);
            short[] pcm = sSynthPcmCache.get(cacheKey);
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
                if (sSynthPcmCache.size() < 48) {
                    sSynthPcmCache.put(cacheKey, pcm);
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
                sGameAudioAttrs = new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                        .build();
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
