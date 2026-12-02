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
import java.util.Locale;

/**
 * Continuous 6-Language Pokémon Battle Voice Command Engine (zh-CN / zh-TW / en / ja / fr / ko).
 * Automatically activates when entering Battle Mode and shuts down cleanly when Battle Mode ends.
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
    private static volatile String sStatusLine = "";

    private PikaVoiceCommander() {}

    public static String getVoiceStatusLine() {
        if (sStatusLine == null || sStatusLine.isEmpty()) {
            return PikaI18n.voiceStandby(PikaI18n.getLang(sAppCtx));
        }
        return sStatusLine;
    }

    public static void onLanguageChanged(final Context ctx) {
        if (ctx != null && sAppCtx == null) {
            sAppCtx = ctx.getApplicationContext();
        }
        final int lang = PikaI18n.getLang(ctx != null ? ctx : sAppCtx);
        sMainHandler.post(() -> {
            if (sBattleListeningWanted) {
                stopAndReleaseOnMain();
                startListeningLoopOnMain();
            } else {
                sStatusLine = PikaI18n.voiceStandby(lang);
            }
        });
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
        final int lang = PikaI18n.getLang(sAppCtx);

        if (!hasAudioPermission(sAppCtx)) {
            sStatusLine = PikaI18n.voiceNeedMicPerm(lang);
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

            String localeTag = PikaI18n.getSpeechLocaleTag(sAppCtx);
            Intent intent = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE, localeTag);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_PREFERENCE, localeTag);
            intent.putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
            intent.putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 5);
            intent.putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, sAppCtx.getPackageName());
            intent.putExtra(RecognizerIntent.EXTRA_SPEECH_INPUT_COMPLETE_SILENCE_LENGTH_MILLIS, 1200L);
            intent.putExtra(RecognizerIntent.EXTRA_SPEECH_INPUT_POSSIBLY_COMPLETE_SILENCE_LENGTH_MILLIS, 900L);

            sIsListeningNow = true;
            sRecognizer.startListening(intent);
            long sinceCmd = System.currentTimeMillis() - sLastCommandTimeMs;
            if (sinceCmd > 3600L || sStatusLine == null || sStatusLine.isEmpty()) {
                sStatusLine = PikaI18n.voiceListeningPrompt(lang);
            }
        } catch (Throwable t) {
            sIsListeningNow = false;
            sStatusLine = PikaI18n.voiceReconnecting(lang);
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
        sStatusLine = PikaI18n.voiceStandby(PikaI18n.getLang(sAppCtx));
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
        int lang = PikaI18n.getLang(sAppCtx);
        String[] mvLabels = PikaI18n.getBattleMoveShortLabels(lang);
        String[] spLabels = PikaI18n.getBattleSpeciesLabels(lang);

        for (String raw : list) {
            if (raw == null || raw.trim().isEmpty()) continue;
            int moveId = matchPokemonMoveKeyword(raw);
            if (moveId >= 0) {
                long now = System.currentTimeMillis();
                if (moveId == sLastCommandMove && (now - sLastCommandTimeMs) < 1850L) {
                    return;
                }
                sLastCommandTimeMs = now;
                sLastCommandMove = moveId;
                PikaNative.nativeQueueVoiceBattleMove(moveId);
                String mvLabel;
                if (moveId >= 100 && moveId < 100 + mvLabels.length) {
                    mvLabel = mvLabels[moveId - 100];
                } else if (moveId >= 200 && moveId < 205) {
                    mvLabel = PikaI18n.allyPrefix(lang) + spLabels[moveId - 200];
                } else if (moveId >= 210 && moveId < 215) {
                    mvLabel = PikaI18n.enemyPrefix(lang) + spLabels[moveId - 210];
                } else if (moveId == 98) {
                    mvLabel = PikaI18n.btnLeaveShort(lang);
                } else if (moveId == 97) {
                    mvLabel = "💛 Pika!";
                } else {
                    mvLabel = PikaI18n.btnRematchShort(lang);
                }
                sStatusLine = PikaI18n.voiceRecognized(lang, raw.trim(), mvLabel);
                Log.i(TAG, "Voice Battle Command matched: \"" + raw + "\" -> cmdId=" + moveId);
                return;
            }
        }

        if (isFinal && !list.get(0).trim().isEmpty()) {
            Log.d(TAG, "Unmatched battle speech: " + list.get(0));
        }
    }

    /**
     * Matches spoken move & roster keywords across all 6 languages
     * (Simplified Chinese, Traditional Chinese, English, Japanese, French, Korean).
     */
    public static int matchPokemonMoveKeyword(String raw) {
        String s = raw.toLowerCase(Locale.ROOT)
                .replace(" ", "")
                .replace("-", "")
                .replace("'", "")
                .replace("’", "")
                .replace("，", "")
                .replace("。", "")
                .replace("！", "")
                .replace("!", "")
                .replace(",", "");

        // 100: ⚡ Thunderbolt / 十万伏特 / 十萬伏特 / 10まんボルト / Tonnerre / 10만볼트
        if (s.contains("十万伏特") || s.contains("十萬伏特") || s.contains("10万伏特") || s.contains("10萬伏特")
                || s.contains("十万福特") || s.contains("十万伏") || s.contains("打雷") || s.contains("放电") || s.contains("放電")
                || s.contains("thunderbolt") || s.contains("10まんボルト") || s.contains("10万ボルト") || s.contains("十万ボルト")
                || s.contains("まんボルト") || s.contains("tonnerre") || s.contains("10만볼트") || s.contains("십만볼트")) {
            return 100;
        }
        // 101: 🔥 Fire Blast / 大字爆炎 / だいもんじ / Déflagration / 불대문자
        if (s.contains("大字爆炎") || s.contains("大字爆") || s.contains("大字火") || s.contains("大自爆炎")
                || s.contains("大字暴炎") || s.contains("fireblast") || s.contains("だいもんじ") || s.contains("大文字")
                || s.contains("déflagration") || s.contains("deflagration") || s.contains("불대문자") || s.contains("대문자")) {
            return 101;
        }
        // 102: 🌊 Hydro Pump / 高压水炮 / 高壓水炮 / ハイドロポンプ / Hydrocanon / 하이드로펌프
        if (s.contains("高压水炮") || s.contains("高壓水炮") || s.contains("水炮") || s.contains("超级水炮")
                || s.contains("高压水泡") || s.contains("hydropump") || s.contains("ハイドロポンプ")
                || s.contains("hydrocanon") || s.contains("하이드로펌프")) {
            return 102;
        }
        // 103: 🍃 Leaf Storm / 飞叶风暴 / 飛葉風暴 / リーフストーム / Tempête Verte / 리프스톰
        if (s.contains("飞叶风暴") || s.contains("飛葉風暴") || s.contains("叶暴风") || s.contains("葉暴風")
                || s.contains("飞叶快刀") || s.contains("leafstorm") || s.contains("リーフストーム")
                || s.contains("tempêteverte") || s.contains("tempeteverte") || s.contains("리프스톰")) {
            return 103;
        }
        // 104: ☄️ Draco Meteor / 流星群 / りゅうせいぐん / Draco-Météore / 용성군
        if (s.contains("流星群") || s.contains("天龙流星") || s.contains("龙星群") || s.contains("陨石群") || s.contains("隕石群")
                || s.contains("dracometeor") || s.contains("りゅうせいぐん") || s.contains("dracométéore")
                || s.contains("dracometeore") || s.contains("용성군")) {
            return 104;
        }
        // 105: 🔮 Psychic / 精神强念 / 精神強念 / サイコキネシス / Psyko / 사이코키네시스
        if (s.contains("精神强念") || s.contains("精神強念") || s.contains("精神念力") || s.contains("幻象术") || s.contains("幻象術")
                || s.contains("念力") || s.contains("psychic") || s.contains("サイコキネシス")
                || s.contains("psyko") || s.contains("사이코키네시스")) {
            return 105;
        }
        // 112: 💥 Volt Tackle / 伏特攻击 / 伏特攻擊 / ボルテッカー / Électacle / 볼트태클
        if (s.contains("伏特攻击") || s.contains("伏特攻擊") || s.contains("福特攻击") || s.contains("伏特冲锋") || s.contains("伏特衝鋒")
                || s.contains("volttackle") || s.contains("ボルテッカー")
                || s.contains("électacle") || s.contains("electacle") || s.contains("볼트태클")) {
            return 112;
        }
        // 106: 💨 Quick Attack / 电光一闪 / 電光一閃 / でんこうせっか / Vive-Attaque / 전광석화
        if (s.contains("电光一闪") || s.contains("電光一閃") || s.contains("电光石火") || s.contains("電光石火")
                || s.contains("quickattack") || s.contains("でんこうせっか")
                || s.contains("viveattaque") || s.contains("전광석화")) {
            return 106;
        }
        // 107: 🗡️ Iron Tail / 铁尾 / 鐵尾 / アイアンテール / Queue de Fer / 아이언테일
        if (s.contains("铁尾") || s.contains("鐵尾") || s.contains("钢铁尾") || s.contains("鋼鐵尾") || s.contains("甩尾")
                || s.contains("irontail") || s.contains("アイアンテール")
                || s.contains("queuedef") || s.contains("아이언테일")) {
            return 107;
        }
        // 108: 🔥 Flamethrower / 喷射火焰 / 噴射火焰 / かえんほうしゃ / Lance-Flammes / 화염방사
        if (s.contains("喷射火焰") || s.contains("噴射火焰") || s.contains("火焰放射") || s.contains("火炎放射")
                || s.contains("flamethrower") || s.contains("かえんほうしゃ")
                || s.contains("lanceflamme") || s.contains("화염방사")) {
            return 108;
        }
        // 109: 🐉 Dragon Claw / 龙之爪 / 龍之爪 / ドラゴンクロー / Draco-Griffe / 드래곤클로
        if (s.contains("龙之爪") || s.contains("龍之爪") || s.contains("龙爪") || s.contains("龍爪")
                || s.contains("dragonclaw") || s.contains("ドラゴンクロー")
                || s.contains("dracogriffe") || s.contains("드래곤클로")) {
            return 109;
        }
        // 110: ❄️ Ice Beam / 冰冻光束 / 冰凍光束 / れいとうビーム / Laser Glace / 냉동빔
        if (s.contains("冰冻光束") || s.contains("冰凍光束") || s.contains("急冻光线") || s.contains("急凍光線")
                || s.contains("冷凍ビーム") || s.contains("icebeam") || s.contains("れいとうビーム")
                || s.contains("laserglace") || s.contains("냉동빔")) {
            return 110;
        }
        // 111: 🧪 Sludge Bomb / 污泥炸弹 / 污泥炸彈 / ヘドロばくだん / Bombe Beurk / 오물폭탄
        if (s.contains("污泥炸弹") || s.contains("污泥炸彈") || s.contains("淤泥炸弹") || s.contains("毒炸弹")
                || s.contains("sludgebomb") || s.contains("ヘドロばくだん") || s.contains("ヘドロ爆弾")
                || s.contains("bombebeurk") || s.contains("오물폭탄")) {
            return 111;
        }

        // Roster Switching (Player 200..204, Opponent 210..214)
        boolean switchEnemy = s.contains("对手") || s.contains("對手") || s.contains("敌方") || s.contains("敵方")
                || s.contains("opponent") || s.contains("enemy") || s.contains("相手") || s.contains("상대");
        boolean switchTrigger = switchEnemy || s.contains("派出") || s.contains("换成") || s.contains("換成")
                || s.contains("切换") || s.contains("切換") || s.contains("去吧") || s.contains("出来吧") || s.contains("出來吧")
                || s.contains("choose") || s.contains("switch") || s.contains("go")
                || s.contains("ゆけ") || s.contains("いけ") || s.contains("交代")
                || s.contains("go") || s.contains("envoie") || s.contains("가랏") || s.contains("교체");
        if (switchTrigger) {
            int base = switchEnemy ? 210 : 200;
            if (s.contains("超梦") || s.contains("超夢") || s.contains("mewtwo") || s.contains("ミュウツー") || s.contains("뮤츠")) return base + 4;
            if (s.contains("妙蛙花") || s.contains("妙蛙") || s.contains("venusaur") || s.contains("フシギバナ") || s.contains("florizarre") || s.contains("이상해꽃")) return base + 3;
            if (s.contains("水箭龟") || s.contains("水箭龜") || s.contains("blastoise") || s.contains("カメックス") || s.contains("tortank") || s.contains("거북왕")) return base + 2;
            if (s.contains("喷火龙") || s.contains("噴火龍") || s.contains("charizard") || s.contains("リザードン") || s.contains("dracaufeu") || s.contains("리자몽")) return base + 1;
            if (s.contains("皮卡丘") || s.contains("pikachu") || s.contains("ピカチュウ") || s.contains("피카츄")) return base;
        }

        // 98: Exit Battle
        if (s.contains("退出对战") || s.contains("退出對戰") || s.contains("结束对战") || s.contains("結束對戰")
                || s.contains("exitbattle") || s.contains("バトル終了") || s.contains("対戦終了")
                || s.contains("quitterlecombat") || s.contains("배틀종료")) {
            return 98;
        }
        // 97: Cheer
        if (s.contains("加油") || s.contains("がんばれ") || s.contains("화이팅") || s.contains("파이팅") || s.contains("allez")) {
            return 97;
        }
        // 99: Rematch
        if (s.contains("再来一局") || s.contains("再來一局") || s.contains("再战一场") || s.contains("再戰一場")
                || s.contains("rematch") || s.contains("再戦") || s.contains("revanche") || s.contains("재대결")) {
            return 99;
        }
        return -1;
    }
}
