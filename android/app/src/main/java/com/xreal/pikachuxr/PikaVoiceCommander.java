package com.xreal.pikachuxr;

import android.Manifest;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.util.Log;

import java.util.ArrayList;
import java.util.List;

/**
 * Continuous Pokémon Battle Voice Command Engine.
 * Automatically activates when entering Battle Mode and shuts down cleanly when Battle Mode ends.
 * Recognizes Chinese & homophone battle commands such as:
 *   - "皮卡丘，使用十万伏特！" -> BMOVE_THUNDERBOLT (0)
 *   - "皮卡丘，使用电光一闪！" -> BMOVE_QUICK_ATTACK (1)
 *   - "皮卡丘，使用铁尾！"     -> BMOVE_IRON_TAIL (2)
 *   - "皮卡丘，使用电球！"     -> BMOVE_ELECTRO_BALL (3)
 *   - "皮卡丘，使用伏特攻击！" -> BMOVE_VOLT_TACKLE (4)
 */
public final class PikaVoiceCommander {
    private static final String TAG = "PikachuXR";

    private static final Handler sMainHandler = new Handler(Looper.getMainLooper());
    private static SpeechRecognizer sRecognizer;
    private static Context sAppCtx;
    private static volatile boolean sBattleListeningWanted = false;
    private static volatile boolean sIsListeningNow = false;
    private static volatile long sLastCommandTimeMs = 0L;
    private static volatile int sLastCommandMove = -1;
    private static volatile String sStatusLine = "🎙️ 语音待机（进入对战自动开启语音识别）";

    private static final String[] MOVE_NAMES = new String[]{
            "⚡ 十万伏特",
            "💨 电光一闪",
            "🗡️ 铁尾",
            "🌐 电球",
            "💥 伏特攻击"
    };

    private PikaVoiceCommander() {}

    public static String getVoiceStatusLine() {
        return sStatusLine;
    }

    public static void syncWithBattleState(final Context ctx, final boolean battleActive) {
        if (ctx == null) return;
        if (sBattleListeningWanted == battleActive) return;
        sBattleListeningWanted = battleActive;
        sAppCtx = ctx.getApplicationContext() != null ? ctx.getApplicationContext() : ctx;

        sMainHandler.post(() -> {
            if (sBattleListeningWanted) {
                startListeningLoopOnMain();
            } else {
                stopAndReleaseOnMain();
            }
        });
    }

    public static void forceStop() {
        sBattleListeningWanted = false;
        sMainHandler.post(PikaVoiceCommander::stopAndReleaseOnMain);
    }

    private static boolean hasAudioPermission(Context ctx) {
        if (Build.VERSION.SDK_INT < 23) return true;
        return ctx.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    private static ComponentName discoverRecognitionService(Context ctx) {
        try {
            PackageManager pm = ctx.getPackageManager();
            List<ResolveInfo> list = pm.queryIntentServices(new Intent("android.speech.RecognitionService"), 0);
            if (list != null && !list.isEmpty()) {
                for (ResolveInfo ri : list) {
                    if (ri != null && ri.serviceInfo != null) {
                        String pkg = ri.serviceInfo.packageName;
                        if (pkg != null && (pkg.contains("heytap") || pkg.contains("coloros")
                                || pkg.contains("oplus") || pkg.contains("google")
                                || pkg.contains("xiaomi") || pkg.contains("iflytek")
                                || pkg.contains("baidu"))) {
                            return new ComponentName(pkg, ri.serviceInfo.name);
                        }
                    }
                }
                ResolveInfo first = list.get(0);
                if (first != null && first.serviceInfo != null) {
                    return new ComponentName(first.serviceInfo.packageName, first.serviceInfo.name);
                }
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    private static void startListeningLoopOnMain() {
        sMainHandler.removeCallbacks(sRestartRunnable);
        if (!sBattleListeningWanted || sAppCtx == null) return;

        if (!hasAudioPermission(sAppCtx)) {
            sStatusLine = "🎙️ 请授予麦克风权限以启用语音喊招！（也可手势直戳技能）";
            sMainHandler.postDelayed(sRestartRunnable, 1500L);
            return;
        }

        try {
            if (sRecognizer == null) {
                if (SpeechRecognizer.isRecognitionAvailable(sAppCtx)) {
                    sRecognizer = SpeechRecognizer.createSpeechRecognizer(sAppCtx);
                } else {
                    ComponentName comp = discoverRecognitionService(sAppCtx);
                    if (comp != null) {
                        Log.i(TAG, "Binding explicit SpeechRecognizer service: " + comp.flattenToShortString());
                        sRecognizer = SpeechRecognizer.createSpeechRecognizer(sAppCtx, comp);
                    } else {
                        sRecognizer = SpeechRecognizer.createSpeechRecognizer(sAppCtx);
                    }
                }
                sRecognizer.setRecognitionListener(sListener);
            }

            if (sIsListeningNow) return;

            Intent intent = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE, "zh-CN");
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_PREFERENCE, "zh-CN");
            intent.putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
            intent.putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 5);
            intent.putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, sAppCtx.getPackageName());
            intent.putExtra(RecognizerIntent.EXTRA_SPEECH_INPUT_COMPLETE_SILENCE_LENGTH_MILLIS, 1200L);
            intent.putExtra(RecognizerIntent.EXTRA_SPEECH_INPUT_POSSIBLY_COMPLETE_SILENCE_LENGTH_MILLIS, 900L);

            sIsListeningNow = true;
            sRecognizer.startListening(intent);
            long sinceCmd = System.currentTimeMillis() - sLastCommandTimeMs;
            if (!sStatusLine.startsWith("🎙️ 已识别") || sinceCmd > 3600L) {
                sStatusLine = "🎙️ 语音监听中：请喊「皮卡丘，使用十万伏特 / 铁尾 / 电光一闪 / 电球」";
            }
        } catch (Throwable t) {
            sIsListeningNow = false;
            sStatusLine = "🎙️ 语音服务重连中（手势点击技能始终可用）";
            Log.w(TAG, "SpeechRecognizer start notice: " + t.getMessage());
            sMainHandler.postDelayed(sRestartRunnable, 1200L);
        }
    }

    private static void stopAndReleaseOnMain() {
        sMainHandler.removeCallbacks(sRestartRunnable);
        sIsListeningNow = false;
        if (sRecognizer != null) {
            try { sRecognizer.cancel(); } catch (Throwable ignored) {}
            try { sRecognizer.destroy(); } catch (Throwable ignored) {}
            sRecognizer = null;
        }
        sStatusLine = "🎙️ 语音已关闭（进入宝可梦对战时自动开启）";
    }

    private static final Runnable sRestartRunnable = () -> {
        if (sBattleListeningWanted) {
            startListeningLoopOnMain();
        }
    };

    private static final RecognitionListener sListener = new RecognitionListener() {
        @Override public void onReadyForSpeech(Bundle params) {}
        @Override public void onBeginningOfSpeech() {}
        @Override public void onRmsChanged(float rmsdB) {}
        @Override public void onBufferReceived(byte[] buffer) {}

        @Override
        public void onEndOfSpeech() {
            sIsListeningNow = false;
        }

        @Override
        public void onError(int error) {
            sIsListeningNow = false;
            if (!sBattleListeningWanted) return;
            if (error == SpeechRecognizer.ERROR_RECOGNIZER_BUSY && sRecognizer != null) {
                try { sRecognizer.cancel(); } catch (Throwable ignored) {}
                sMainHandler.postDelayed(sRestartRunnable, 450L);
            } else if (error == SpeechRecognizer.ERROR_CLIENT || error == SpeechRecognizer.ERROR_SERVER) {
                if (sRecognizer != null) {
                    try { sRecognizer.destroy(); } catch (Throwable ignored) {}
                    sRecognizer = null;
                }
                sMainHandler.postDelayed(sRestartRunnable, 600L);
            } else {
                // Normal silence/no-match timeout -> seamlessly continue listening throughout battle!
                sMainHandler.postDelayed(sRestartRunnable, 220L);
            }
        }

        @Override
        public void onResults(Bundle results) {
            sIsListeningNow = false;
            if (results != null) {
                ArrayList<String> matches = results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
                handleRecognizedHypotheses(matches, true);
            }
            if (sBattleListeningWanted) {
                sMainHandler.postDelayed(sRestartRunnable, 200L);
            }
        }

        @Override
        public void onPartialResults(Bundle partialResults) {
            if (partialResults != null) {
                ArrayList<String> partials = partialResults.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
                handleRecognizedHypotheses(partials, false);
            }
        }

        @Override public void onEvent(int eventType, Bundle params) {}
    };

    private static void handleRecognizedHypotheses(List<String> list, boolean isFinal) {
        if (list == null || list.isEmpty() || !PikaNative.isLoaded() || !sBattleListeningWanted) return;

        for (String raw : list) {
            if (raw == null || raw.trim().isEmpty()) continue;
            int moveId = matchPokemonMoveKeyword(raw);
            if (moveId >= 0) {
                long now = System.currentTimeMillis();
                // Prevent partial + final results of the same spoken phrase from double-queuing!
                if (moveId == sLastCommandMove && (now - sLastCommandTimeMs) < 1850L) {
                    return;
                }
                sLastCommandTimeMs = now;
                sLastCommandMove = moveId;
                PikaNative.nativeQueueVoiceBattleMove(moveId);
                String mvLabel = (moveId < MOVE_NAMES.length) ? MOVE_NAMES[moveId]
                        : (moveId == 98 ? "🏳️ 退出对战" : (moveId == 97 ? "💛 皮卡丘元气回应" : "🔄 再战一场"));
                sStatusLine = "🎙️ 已识别「" + raw.trim() + "」→ " + mvLabel;
                Log.i(TAG, "Voice Battle Command matched: \"" + raw + "\" -> moveId=" + moveId);
                return;
            }
        }

        if (isFinal && !list.get(0).trim().isEmpty()) {
            Log.d(TAG, "Unmatched battle speech: " + list.get(0));
        }
    }

    /**
     * Matches spoken Mandarin / English move keywords + common ASR homophones:
     *   0 = 十万伏特, 1 = 电光一闪, 2 = 铁尾, 3 = 电球, 4 = 伏特攻击, 99 = 再来一局
     */
    public static int matchPokemonMoveKeyword(String raw) {
        String s = raw.toLowerCase()
                .replace(" ", "")
                .replace("，", "")
                .replace("。", "")
                .replace("！", "")
                .replace("!", "")
                .replace(",", "");

        // 0: ⚡ 十万伏特 (Check BEFORE 伏特攻击 so "十万伏特" never collides with "伏特"!)
        if (s.contains("十万伏特") || s.contains("10万伏特") || s.contains("十万福特") || s.contains("10万福特")
                || s.contains("十万伏") || s.contains("10万伏") || s.contains("十万福") || s.contains("十万富特")
                || s.contains("十万博特") || s.contains("十万模特") || s.contains("打雷") || s.contains("放电")
                || s.contains("thunderbolt")) {
            return 0;
        }
        // 4: 💥 伏特攻击 / 伏特冲锋
        if (s.contains("伏特攻击") || s.contains("福特攻击") || s.contains("伏特冲锋") || s.contains("福特冲锋")
                || s.contains("高压伏特") || s.contains("终极伏特") || s.contains("必杀技") || s.contains("volttackle")) {
            return 4;
        }
        // 1: 💨 电光一闪
        if (s.contains("电光一闪") || s.contains("电光一山") || s.contains("电光衣衫") || s.contains("电光一扇")
                || s.contains("电光石火") || s.contains("电光闪") || s.contains("电光一") || s.contains("quickattack")) {
            return 1;
        }
        // 2: 🗡️ 铁尾
        if (s.contains("铁尾") || s.contains("铁伟") || s.contains("铁卫") || s.contains("铁委")
                || s.contains("铁味") || s.contains("贴尾") || s.contains("钢铁尾") || s.contains("铁尾巴")
                || s.contains("甩尾") || s.contains("irontail")) {
            return 2;
        }
        // 3: 🌐 电球 / 高压电球
        if (s.contains("电球") || s.contains("点球") || s.contains("电求") || s.contains("电秋")
                || s.contains("闪电球") || s.contains("高压电") || s.contains("electroball")) {
            return 3;
        }
        // 98: 🏳️ 退出对战 / 结束对战
        if (s.contains("退出对战") || s.contains("结束对战") || s.contains("返回陪伴") || s.contains("不打了")) {
            return 98;
        }
        // 97: 💛 皮卡丘加油 (Cute battle cheer acknowledgment without losing queued skill!)
        if (s.contains("加油") || s.contains("上吧皮卡丘") || s.contains("皮卡丘上吧")) {
            return 97;
        }
        // 99: 🔄 再战一场 / 满血复活
        if (s.contains("再来一局") || s.contains("再战一场") || s.contains("再来一次")
                || s.contains("满血复活") || s.contains("站起来")) {
            return 99;
        }
        return -1;
    }
}
