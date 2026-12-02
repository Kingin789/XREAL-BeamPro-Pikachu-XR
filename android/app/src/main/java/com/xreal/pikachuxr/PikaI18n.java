package com.xreal.pikachuxr;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;

import java.util.Locale;

/**
 * Full 6-Language Localization Engine for Pikachu Spatial Partner XR:
 *   0 = 简体中文 (zh-CN)
 *   1 = 繁體中文 (zh-TW)
 *   2 = English  (en-US)
 *   3 = 日本語   (ja-JP)
 *   4 = Français (fr-FR)
 *   5 = 한국어   (ko-KR)
 *
 * Covers both Phone UI (Controller & Home), System Toasts/Dialogs, Battle Voice Recognition,
 * and Live Hot-Swappable 3D OpenGL Spatial UI Cards/Buttons/Nameplates inside XREAL Glasses!
 */
public final class PikaI18n {
    public static final int LANG_ZH_CN = 0;
    public static final int LANG_ZH_TW = 1;
    public static final int LANG_EN    = 2;
    public static final int LANG_JA    = 3;
    public static final int LANG_FR    = 4;
    public static final int LANG_KO    = 5;
    public static final int LANG_COUNT = 6;

    private static final String PREFS_NAME = "pikachu_xr_prefs";
    private static final String KEY_APP_LANG = "app_language";

    private static volatile int sCachedLang = -1;

    private PikaI18n() {}

    public static final String[] LANG_PILL_LABELS = new String[]{
        "🌐 简中", "🌐 繁體", "🌐 EN", "🌐 日本語", "🌐 FR", "🌐 한국어"
    };

    public static final String[] LANG_MENU_NAMES = new String[]{
        "🇨🇳 简体中文 (Simplified Chinese)",
        "🇹🇼 繁體中文 (Traditional Chinese)",
        "🇺🇸 English",
        "🇯🇵 日本語 (Japanese)",
        "🇫🇷 Français (French)",
        "🇰🇷 한국어 (Korean)"
    };

    public static final String[] LANG_BCP47 = new String[]{
        "zh-CN", "zh-TW", "en-US", "ja-JP", "fr-FR", "ko-KR"
    };

    public static int detectSystemDefaultLang() {
        try {
            Locale loc = Locale.getDefault();
            if (loc == null) return LANG_ZH_CN;
            String lang = loc.getLanguage() != null ? loc.getLanguage().toLowerCase(Locale.US) : "";
            String country = loc.getCountry() != null ? loc.getCountry().toUpperCase(Locale.US) : "";
            String script = loc.getScript() != null ? loc.getScript().toLowerCase(Locale.US) : "";
            if ("ja".equals(lang)) return LANG_JA;
            if ("ko".equals(lang)) return LANG_KO;
            if ("fr".equals(lang)) return LANG_FR;
            if ("en".equals(lang)) return LANG_EN;
            if ("zh".equals(lang)) {
                if ("TW".equals(country) || "HK".equals(country) || "MO".equals(country)
                        || script.contains("hant")) {
                    return LANG_ZH_TW;
                }
                return LANG_ZH_CN;
            }
        } catch (Throwable ignored) {
        }
        return LANG_ZH_CN;
    }

    public static int getLang(Context ctx) {
        if (sCachedLang >= 0 && sCachedLang < LANG_COUNT) {
            return sCachedLang;
        }
        int detected = detectSystemDefaultLang();
        if (ctx == null) {
            sCachedLang = detected;
            return detected;
        }
        try {
            int saved = ctx.getApplicationContext()
                    .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                    .getInt(KEY_APP_LANG, -1);
            if (saved >= 0 && saved < LANG_COUNT) {
                sCachedLang = saved;
                return saved;
            }
        } catch (Throwable ignored) {
        }
        sCachedLang = detected;
        return detected;
    }

    public static void setLang(Context ctx, int lang) {
        int clamped = Math.max(0, Math.min(LANG_COUNT - 1, lang));
        sCachedLang = clamped;
        if (ctx != null) {
            try {
                ctx.getApplicationContext()
                        .getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                        .edit()
                        .putInt(KEY_APP_LANG, clamped)
                        .apply();
            } catch (Throwable ignored) {
            }
        }
        PikaNative.requestReloadUiTextures();
        PikaVoiceCommander.onLanguageChanged(ctx);
    }

    public static String getLangPill(Context ctx) {
        return LANG_PILL_LABELS[getLang(ctx)];
    }

    public static String getSpeechLocaleTag(Context ctx) {
        return LANG_BCP47[getLang(ctx)];
    }

    public static void showLanguageDialog(final Activity activity, final Runnable onChanged) {
        if (activity == null || activity.isFinishing()) return;
        final int cur = getLang(activity);
        try {
            new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle("🌐 语言 / Language / 言語 / Langue / 언어")
                    .setSingleChoiceItems(LANG_MENU_NAMES, cur, (dialog, which) -> {
                        dialog.dismiss();
                        if (which != cur) {
                            setLang(activity, which);
                            PikaNative.dispatchFeedback(activity.getApplicationContext(), (7 << 8) | 6);
                            if (onChanged != null) {
                                onChanged.run();
                            }
                        }
                    })
                    .setNegativeButton(cancelLabel(cur), null)
                    .show();
        } catch (Throwable ignored) {
        }
    }

    public static String cancelLabel(int l) {
        return pick(l, "取消", "取消", "Cancel", "キャンセル", "Annuler", "취소");
    }

    private static String pick(int l, String cn, String tw, String en, String ja, String fr, String ko) {
        switch (l) {
            case LANG_ZH_TW: return tw;
            case LANG_EN:    return en;
            case LANG_JA:    return ja;
            case LANG_FR:    return fr;
            case LANG_KO:    return ko;
            default:         return cn;
        }
    }

    // ========================================================================
    // 1. Official Pokémon Species & 13 Moves (6 Languages)
    // ========================================================================
    private static final String[][] SPECIES_LABELS = new String[][]{
        {"⚡皮卡丘", "🔥喷火龙", "🌊水箭龟", "🍃妙蛙花", "🔮超梦"},
        {"⚡皮卡丘", "🔥噴火龍", "🌊水箭龜", "🍃妙蛙花", "🔮超夢"},
        {"⚡Pikachu", "🔥Charizard", "🌊Blastoise", "🍃Venusaur", "🔮Mewtwo"},
        {"⚡ピカチュウ", "🔥リザードン", "🌊カメックス", "🍃フシギバナ", "🔮ミュウツー"},
        {"⚡Pikachu", "🔥Dracaufeu", "🌊Tortank", "🍃Florizarre", "🔮Mewtwo"},
        {"⚡피카츄", "🔥리자몽", "🌊거북왕", "🍃이상해꽃", "🔮뮤츠"}
    };

    private static final String[][] MOVE_SHORT_LABELS = new String[][]{
        {"⚡十万伏特", "🔥大字爆炎", "🌊高压水炮", "🍃飞叶风暴", "☄️流星群", "🔮精神强念",
         "💨电光一闪", "🗡️铁尾", "🔥喷射火焰", "🐉龙之爪", "❄️冰冻光束", "🧪污泥炸弹", "💥伏特攻击"},
        {"⚡十萬伏特", "🔥大字爆炎", "🌊高壓水炮", "🍃飛葉風暴", "☄️流星群", "🔮精神強念",
         "💨電光一閃", "🗡️鐵尾", "🔥噴射火焰", "🐉龍之爪", "❄️冰凍光束", "🧪污泥炸彈", "💥伏特攻擊"},
        {"⚡Thunderbolt", "🔥Fire Blast", "🌊Hydro Pump", "🍃Leaf Storm", "☄️Draco Meteor", "🔮Psychic",
         "💨Quick Attack", "🗡️Iron Tail", "🔥Flamethrower", "🐉Dragon Claw", "❄️Ice Beam", "🧪Sludge Bomb", "💥Volt Tackle"},
        {"⚡10まんボルト", "🔥だいもんじ", "🌊ハイドロポンプ", "🍃リーフストーム", "☄️りゅうせいぐん", "🔮サイコキネシス",
         "💨でんこうせっか", "🗡️アイアンテール", "🔥かえんほうしゃ", "🐉ドラゴンクロー", "❄️れいとうビーム", "🧪ヘドロばくだん", "💥ボルテッカー"},
        {"⚡Tonnerre", "🔥Déflagration", "🌊Hydrocanon", "🍃Tempête Verte", "☄️Draco-Météore", "🔮Psyko",
         "💨Vive-Attaque", "🗡️Queue de Fer", "🔥Lance-Flammes", "🐉Draco-Griffe", "❄️Laser Glace", "🧪Bombe Beurk", "💥Électacle"},
        {"⚡10만볼트", "🔥불대문자", "🌊하이드로펌프", "🍃리프스톰", "☄️용성군", "🔮사이코키네시스",
         "💨전광석화", "🗡️아이언테일", "🔥화염방사", "🐉드래곤클로", "❄️냉동빔", "🧪오물폭탄", "💥볼트태클"}
    };

    private static final String[][] MOVE_SUB_DESCS = new String[][]{
        {"电系 · 威力95 · 3D分叉雷霆!", "火系 · 威力110 · 立体大字火墙!", "水系 · 威力110 · 双螺旋水柱!",
         "草系 · 威力115 · 140叶龙卷风!", "龙系 · 威力120 · 裂隙八连陨石!", "超能 · 威力95 · 悬浮色散力场!",
         "一般 · 威力65 · 先制Z字疾冲!", "钢系 · 威力100 · 金属空翻重劈!", "火系 · 威力90 · 炽焰洪流灼烧!",
         "龙系 · 威力85 · 翠绿龙焰撕裂!", "冰系 · 威力90 · 30%寒冰冻结!", "毒系 · 威力90 · 35%剧毒侵蚀!",
         "电系 · 威力120 · 雷霆舍身冲撞!"},
        {"電系 · 威力95 · 3D分叉雷霆!", "火系 · 威力110 · 立體大字火牆!", "水系 · 威力110 · 雙螺旋水柱!",
         "草系 · 威力115 · 140葉龍捲風!", "龍系 · 威力120 · 裂隙八連隕石!", "超能 · 威力95 · 懸浮色散力場!",
         "一般 · 威力65 · 先制Z字疾衝!", "鋼系 · 威力100 · 金屬空翻重劈!", "火系 · 威力90 · 熾焰洪流灼傷!",
         "龍系 · 威力85 · 翠綠龍焰撕裂!", "冰系 · 威力90 · 30%寒冰凍結!", "毒系 · 威力90 · 35%劇毒侵蝕!",
         "電系 · 威力120 · 雷霆捨身衝撞!"},
        {"Electric · Pwr 95 · 3D Forked Arc!", "Fire · Pwr 110 · 3D Kanji Fire Wall!", "Water · Pwr 110 · Twin Spiral Jet!",
         "Grass · Pwr 115 · 140-Leaf Vortex!", "Dragon · Pwr 120 · 8 Rift Meteors!", "Psychic · Pwr 95 · 3-Axis Gravity!",
         "Normal · Pwr 65 · +1 Priority Dash!", "Steel · Pwr 100 · Chrome Flip Slam!", "Fire · Pwr 90 · Searing Flame!",
         "Dragon · Pwr 85 · Emerald Slash!", "Ice · Pwr 90 · 30% Freeze!", "Poison · Pwr 90 · 35% Poison!",
         "Electric · Pwr 120 · Volt Rush!"},
        {"でんき · 威力95 · 3D分岐雷撃!", "ほのお · 威力110 · 立体大文字炎壁!", "みず · 威力110 · 二重螺旋水柱!",
         "くさ · 威力115 · 140枚竜巻!", "ドラゴン · 威力120 · 8連隕石!", "エスパー · 威力95 · 浮遊重力場!",
         "ノーマル · 威力65 · 先制高速!", "はがね · 威力100 · 宙返り斬撃!", "ほのお · 威力90 · 灼熱火炎!",
         "ドラゴン · 威力85 · 竜爪裂き!", "こおり · 威力90 · 30%こおり!", "どく · 威力90 · 35%もうどく!",
         "でんき · 威力120 · 電撃突進!"},
        {"Électrik · Puis.95 · Éclair 3D!", "Feu · Puis.110 · Mur de Feu «大»!", "Eau · Puis.110 · Double Spirale!",
         "Plante · Puis.115 · 140 Feuilles!", "Dragon · Puis.120 · 8 Météores!", "Psy · Puis.95 · Lévitation 3D!",
         "Normal · Puis.65 · Priorité +1!", "Acier · Puis.100 · Salto Acier!", "Feu · Puis.90 · Jet Ardent!",
         "Dragon · Puis.85 · Griffes!", "Glace · Puis.90 · 30% Gel!", "Poison · Puis.90 · 35% Poison!",
         "Électrik · Puis.120 · Charge Volt!"},
        {"전기 · 위력95 · 3D 번개체인!", "불꽃 · 위력110 · 입체 대문자 화염!", "물 · 위력110 · 이중 나선 수류!",
         "풀 · 위력115 · 140잎 회오리!", "드래곤 · 위력120 · 8연속 운석!", "에스퍼 · 위력95 · 염동력 중력장!",
         "노말 · 위력65 · 선제 고속돌진!", "강철 · 위력100 · 공중제비 강타!", "불꽃 · 위력90 · 작열 화염!",
         "드래곤 · 위력85 · 용의 발톱!", "얼음 · 위력90 · 30% 얼음!", "독 · 위력90 · 35% 맹독!",
         "전기 · 위력120 · 전격 돌진!"}
    };

    public static String[] getBattleSpeciesLabels(int l) {
        return SPECIES_LABELS[Math.max(0, Math.min(5, l))];
    }

    public static String[] getBattleMoveShortLabels(int l) {
        return MOVE_SHORT_LABELS[Math.max(0, Math.min(5, l))];
    }

    public static String[] getBattleMoveSubDescs(int l) {
        return MOVE_SUB_DESCS[Math.max(0, Math.min(5, l))];
    }

    // ========================================================================
    // 2. 24 Skeletal Actions Labels & 3D Info Cards (6 Languages)
    // ========================================================================
    private static final String[][] SHORT_ACTIONS = new String[][]{
        {"01 待机呼吸", "02 挥手招呼", "03 欢呼连跳", "04 摸头撒娇", "05 戳肚大笑", "06 十万伏特",
         "07 铁尾劈击", "08 高压电球", "09 电光一闪", "10 伏特冲锋", "11 捧吃树果", "12 瞌睡蜷眠",
         "13 惊醒抖毛", "14 歪头好奇", "15 卖萌比耶", "16 四足小跑", "17 双足散步", "18 开心热舞",
         "19 后空翻秀", "20 生气跺脚", "21 委屈垂耳", "22 晕眩转星", "23 摇尾讨好", "24 精灵球秀"},
        {"01 待機呼吸", "02 揮手招呼", "03 歡呼連跳", "04 摸頭撒嬌", "05 戳肚大笑", "06 十萬伏特",
         "07 鐵尾劈擊", "08 高壓電球", "09 電光一閃", "10 伏特衝鋒", "11 捧吃樹果", "12 瞌睡蜷眠",
         "13 驚醒抖毛", "14 歪頭好奇", "15 賣萌比耶", "16 四足小跑", "17 雙足散步", "18 開心熱舞",
         "19 後空翻秀", "20 生氣跺腳", "21 委屈垂耳", "22 暈眩轉星", "23 搖尾討好", "24 精靈球秀"},
        {"01 Idle Breath", "02 Wave Hello", "03 Happy Jump", "04 Head Pet", "05 Belly Laugh", "06 Thunderbolt",
         "07 Iron Tail", "08 Electro Ball", "09 Quick Attack", "10 Volt Tackle", "11 Eat Berry", "12 Sleepy Nap",
         "13 Wake Shake", "14 Curious Tilt", "15 Cute V-Pose", "16 Quad Run", "17 Waddle Walk", "18 Happy Dance",
         "19 Backflip", "20 Angry Stomp", "21 Sad Droop", "22 Dizzy Stars", "23 Tail Wag", "24 PokéBall"},
        {"01 待機呼吸", "02 手振り挨拶", "03 連続ジャンプ", "04 なでなで", "05 お腹くすぐり", "06 10まんボルト",
         "07 アイアンテール", "08 エレキボール", "09 でんこうせっか", "10 ボルテッカー", "11 きのみ食事", "12 うとうと昼寝",
         "13 びっくり身震い", "14 首かしげ", "15 ピースポーズ", "16 四足かけっこ", "17 よちよち歩き", "18 ハッピーダンス",
         "19 バク宙ショー", "20 ぷんぷん足踏み", "21 しょんぼり垂れ耳", "22 目回し星", "23 しっぽ振り", "24 モンスターボール"},
        {"01 Repos Vivant", "02 Coucou", "03 Saut Joyeux", "04 Caresse Tête", "05 Chatouille", "06 Tonnerre",
         "07 Queue de Fer", "08 Boule Élek", "09 Vive-Attaque", "10 Électacle", "11 Manger Baie", "12 Petite Sieste",
         "13 Frisson Réveil", "14 Tête Penchée", "15 Pose V", "16 Course 4 Pattes", "17 Marche", "18 Danse Joyeuse",
         "19 Salto Arrière", "20 Colère", "21 Oreilles Basses", "22 Étourdi", "23 Remue-Queue", "24 Poké Ball"},
        {"01 대기 호흡", "02 손인사", "03 신나는 점프", "04 쓰담쓰담", "05 배 간지럼", "06 10만볼트",
         "07 아이언테일", "08 일렉트릭볼", "09 전광석화", "10 볼트태클", "11 나무열매 먹기", "12 꾸벅 낮잠",
         "13 화들짝 털기", "14 갸우뚱 호기심", "15 브이 포즈", "16 네발 달리기", "17 뒤뚱 산책", "18 신나는 댄스",
         "19 백플립 쇼", "20 화남 발구르기", "21 시무룩 귀처짐", "22 어질어질 별", "23 꼬리 흔들기", "24 몬스터볼 쇼"}
    };

    public static String[] getShortActionLabels(int l) {
        return SHORT_ACTIONS[Math.max(0, Math.min(5, l))];
    }

    public static String[][] getActionCards(int l) {
        if (l == LANG_ZH_CN) return PikaNative.ACTION_CARDS;
        String[] shorts = getShortActionLabels(l);
        String meta = pick(l,
                "48骨骼全身实时解算 + 6DoF眼神追随 + 耳尾弹簧物理",
                "48骨骼全身即時解算 + 6DoF眼神追隨 + 耳尾彈簧物理",
                "48-Bone Live Rig + 6DoF Eye Gaze IK + Ear/Tail Spring Physics",
                "48ボーン全身IK + 6DoF視線追従 + 耳・しっぽ物理演算",
                "Squelette 48 Os Temps Réel + Regard 6DoF + Physique Oreilles/Queue",
                "48본 실시간 스켈레탈 + 6DoF 시선 추적 + 귀·꼬리 스프링 물리");
        String desc = pick(l,
                "伸手抚摸头顶、戳红脸颊、拨长耳朵、挠肚皮或使用训犬手势实时互动！",
                "伸手撫摸頭頂、戳紅臉頰、撥長耳朵、撓肚皮或使用訓犬手勢即時互動！",
                "Reach out to pet head, poke cheeks, brush ears, tickle belly, or use hand gestures!",
                "頭をなでる・ほっぺをつつく・耳に触れる・手のひら召喚など裸手で直接ふれあえます！",
                "Touchez la tête, les joues, les oreilles, le ventre ou utilisez vos gestes mains nues !",
                "머리 쓰다듬기, 볼 찌르기, 귀 건드리기, 손바닥 소환 등 맨손 제스처로 교감하세요!");
        String[][] out = new String[24][3];
        for (int i = 0; i < 24; i++) {
            String num = String.format(Locale.US, "[%02d/24] ", i + 1);
            String cleanName = shorts[i].length() > 3 ? shorts[i].substring(3) : shorts[i];
            out[i][0] = (l == LANG_EN)
                    ? (num + cleanName + " · Live 3D Pose")
                    : (num + cleanName + " · " + SHORT_ACTIONS[LANG_EN][i].substring(3));
            out[i][1] = meta;
            out[i][2] = desc;
        }
        return out;
    }

    // ========================================================================
    // 3. 3D Spatial Buttons, Wrist Menu & 68 Banners (6 Languages)
    // ========================================================================
    private static final String[][] SPATIAL_BTNS = new String[][]{
        {"◀ 上一动作", "下一动作 ▶", "🔄 自动轮播", "🏠空间/🎯眼前", "⚡ 十万伏特", "🍓 喂食物",
         "🤲 唤上掌心", "🎾 丢球捡回", "♂/♀ 切换尾巴", "✨ 闪光异色", "🐉 非人形兽", "🚪 返回AR", "⚔️ 宝可梦对战"},
        {"◀ 上一動作", "下一動作 ▶", "🔄 自動輪播", "🏠空間/🎯眼前", "⚡ 十萬伏特", "🍓 餵食物",
         "🤲 喚上掌心", "🎾 丟球撿回", "♂/♀ 切換尾巴", "✨ 閃光異色", "🐉 非人形獸", "🚪 返回AR", "⚔️ 寶可夢對戰"},
        {"◀ Prev", "Next ▶", "🔄 Auto Play", "🏠Room/🎯Desk", "⚡ Thunderbolt", "🍓 Feed Berry",
         "🤲 To Palm", "🎾 Fetch Ball", "♂/♀ Tail", "✨ Shiny", "🐉 Spirit Beast", "🚪 Exit AR", "⚔️ Battle"},
        {"◀ 前へ", "次へ ▶", "🔄 自動再生", "🏠空間/🎯目の前", "⚡ 10まんボルト", "🍓 きのみ",
         "🤲 手のひらへ", "🎾 ボール遊び", "♂/♀ しっぽ", "✨ 色違い", "🐉 幻霊獣", "🚪 AR終了", "⚔️ ポケモン対戦"},
        {"◀ Préc.", "Suiv. ▶", "🔄 Auto", "🏠Pièce/🎯Face", "⚡ Tonnerre", "🍓 Nourrir",
         "🤲 Sur Paume", "🎾 Lancer Balle", "♂/♀ Queue", "✨ Chromatique", "🐉 Bête Esprit", "🚪 Quitter", "⚔️ Combat"},
        {"◀ 이전 동작", "다음 동작 ▶", "🔄 자동재생", "🏠공간/🎯눈앞", "⚡ 10만볼트", "🍓 열매 주기",
         "🤲 손바닥 위로", "🎾 공놀이", "♂/♀ 꼬리전환", "✨ 색이 다른", "🐉 정령수", "🚪 AR 종료", "⚔️ 포켓몬 배틀"}
    };

    private static final String[][] WRIST_BTNS = new String[][]{
        {"🤲上掌心", "🍓喂食物", "🎾丢球玩", "🏠/🎯模式"},
        {"🤲上掌心", "🍓餵食物", "🎾丟球玩", "🏠/🎯模式"},
        {"🤲Palm", "🍓Feed", "🎾Fetch", "🏠/🎯Mode"},
        {"🤲手の上", "🍓きのみ", "🎾ボール", "🏠/🎯切替"},
        {"🤲Paume", "🍓Baie", "🎾Balle", "🏠/🎯Mode"},
        {"🤲손바닥", "🍓먹이", "🎾공놀이", "🏠/🎯모드"}
    };

    public static String[] getSpatialButtonLabels(int l) {
        return SPATIAL_BTNS[Math.max(0, Math.min(5, l))];
    }

    public static String[] getWristLabels(int l) {
        return WRIST_BTNS[Math.max(0, Math.min(5, l))];
    }

    public static String[] getGestureBanners(int l, String[] cnBanners) {
        if (l == LANG_ZH_CN) return cnBanners;
        String[] out = new String[cnBanners.length];
        String[] sp = getBattleSpeciesLabels(l);
        String[] mv = getBattleMoveShortLabels(l);
        for (int i = 0; i < cnBanners.length; i++) {
            switch (i) {
                case 0:
                    out[i] = pick(l, cnBanners[i],
                            "🏠 空間夥伴在線 · 🤲掌心朝上喚上掌心 / ▼頂部小三角展開【🍓餵食物 · ⚔️寶可夢對戰 · 🎾丟球】！",
                            "🏠 Spatial Partner Online · 🤲 Palm-up to summon / Tap ▼ top gem for [🍓Feed · ⚔️Battle · 🎾Fetch]!",
                            "🏠 空間パートナー起動中 · 🤲手のひらを上に向けて召喚 / 上部の▼で【🍓きのみ・⚔️対戦・🎾ボール】展開！",
                            "🏠 Partenaire XR en ligne · 🤲 Paume vers le haut / Touchez ▼ en haut pour [🍓Baie · ⚔️Combat · 🎾Balle] !",
                            "🏠 공간 파트너 온라인 · 🤲 손바닥 위로 소환 / 상단 ▼ 터치로 [🍓열매 · ⚔️배틀 · 🎾공놀이] 열기!");
                    break;
                case 1:
                    out[i] = pick(l, cnBanners[i],
                            "💕 正在摸頭撫摸 · 皮卡丘仰頭蹭掌心撒嬌 Pika-Pika！",
                            "💕 Petting Head · Pikachu nuzzles into your palm happily! Pika-Pika!",
                            "💕 なでなで中 · ピカチュウが気持ちよさそうに甘えています Pika-Pika！",
                            "💕 Caresse sur la tête · Pikachu se blottit joyeusement contre votre main !",
                            "💕 머리 쓰다듬는 중 · 피카츄가 기분 좋게 손바닥에 비비며 애교 부려요!");
                    break;
                case 2:
                    out[i] = pick(l, cnBanners[i],
                            "⚡ 觸碰紅臉頰電氣囊 · 金色電火花即時跳躍指尖！",
                            "⚡ Poked Electric Cheek · Golden sparks dance across your fingertip!",
                            "⚡ ほっぺの電気袋にタッチ · 金色の火花が指先に弾けます！",
                            "⚡ Joue électrique touchée · Des étincelles dorées crépitent sous vos doigts !",
                            "⚡ 볼 전기주머니 터치 · 금빛 전기 스파크가 손끝에서 튀어요!");
                    break;
                case 5:
                    out[i] = pick(l, cnBanners[i],
                            "😆 戳中軟萌小肚皮 · 皮卡丘仰身哈哈大笑！",
                            "😆 Belly Tickled · Pikachu rolls back laughing out loud!",
                            "😆 お腹こちょこちょ · ピカチュウが大笑いしています！",
                            "😆 Chatouille au ventre · Pikachu éclate de rire !",
                            "😆 배 간지럼 성공 · 피카츄가 까르르 웃으며 발을 굴러요!");
                    break;
                case 6:
                case 37:
                    out[i] = "⚡ " + mv[0] + " !!";
                    break;
                case 36:
                    out[i] = pick(l, cnBanners[i],
                            "⚔️ 寶可夢空間對戰開啟！裸手點擊技能卡/換寵 或 直接語音喊招！",
                            "⚔️ Pokémon Spatial Battle Started! Tap 3D move cards or speak move names!",
                            "⚔️ ポケモン空間バトル開始！裸手で技カードをタップするか声で技を叫ぼう！",
                            "⚔️ Combat Spatial Pokémon lancé ! Touchez une carte 3D ou dites l'attaque à voix haute !",
                            "⚔️ 포켓몬 공간 배틀 시작! 맨손으로 기술 카드를 누르거나 음성으로 외치세요!");
                    break;
                case 42: out[i] = "🔥 " + mv[8] + " !!"; break;
                case 43: out[i] = "🔥 " + mv[1] + " !!"; break;
                case 44: out[i] = "🐉 " + mv[9] + " !!"; break;
                case 46:
                    out[i] = pick(l, cnBanners[i],
                            "🏆 對戰勝利！慢鏡頭擊倒達成！點擊【再戰一場】解鎖異色寶可夢！",
                            "🏆 Victory! Slow-Mo KO! Tap [Rematch] to unlock Shiny Pokémon!",
                            "🏆 バトル勝利！スローモーションKO！『再戦』で色違いポケモン解放！",
                            "🏆 Victoire ! KO au ralenti ! Touchez [Revanche] pour débloquer les Chromatiques !",
                            "🏆 배틀 승리! 슬로모션 KO! [재대결]을 눌러 색이 다른 포켓몬을 해금하세요!");
                    break;
                case 47:
                    out[i] = pick(l, cnBanners[i],
                            "😵 我方體力耗盡… 點擊【再戰一場】滿血重戰！",
                            "😵 Pokémon fainted... Tap [Rematch] for a full-HP rematch!",
                            "😵 体力切れ…『再戦』をタップして全回復で再挑戦しよう！",
                            "😵 Pokémon K.O.… Touchez [Revanche] pour rejouer avec tous vos PV !",
                            "😵 체력이 다했습니다… [재대결]을 눌러 풀컨디션으로 다시 도전하세요!");
                    break;
                case 49:
                    out[i] = pick(l, cnBanners[i],
                            "☝️ 已鎖定指揮指尖！現在手指繞一圈，指揮皮卡丘【360°後空翻】！",
                            "☝️ Finger Locked! Draw a circle in the air to command a [360° Backflip]!",
                            "☝️ 指先ロック完了！空中で円を描いて【360°バク宙】を指示しよう！",
                            "☝️ Doigt verrouillé ! Tracez un cercle en l'air pour commander un [Salto 360°] !",
                            "☝️ 손가락 잠금 완료! 공중에 원을 그려 [360° 백플립]을 지시하세요!");
                    break;
                case 50:
                    out[i] = pick(l, cnBanners[i],
                            "🤸 訓犬指令達成！指尖繞圈 → 皮卡丘漂亮完成【360°後空翻】！",
                            "🤸 Trick Complete! Circle command -> Clean [360° Backflip]!",
                            "🤸 トリック成功！円描きコマンドで華麗な【360°バク宙】！",
                            "🤸 Tour réussi ! Superbe [Salto Arrière 360°] de Pikachu !",
                            "🤸 묘기 성공! 원 그리기 지시로 멋진 [360° 백플립] 완성!");
                    break;
                case 52:
                    out[i] = pick(l, cnBanners[i],
                            "🐶 訓犬手勢【坐下！】 · 皮卡丘端正坐好等指令！",
                            "🐶 Command [Sit!] · Pikachu sits neatly waiting for your cue!",
                            "🐶 ハンドサイン【おすわり！】 · ピカチュウがきちんとお座りしました！",
                            "🐶 Ordre [Assis !] · Pikachu s'assoit sagement !",
                            "🐶 훈련 제스처 [앉아!] · 피카츄가 얌전히 앉아 다음 지시를 기다려요!");
                    break;
                case 53:
                    out[i] = pick(l, cnBanners[i],
                            "🐶 訓犬手勢【趴下！】 · 再壓手一次可指揮打滾！",
                            "🐶 Command [Lie Down!] · Press palm down again to Roll Over!",
                            "🐶 ハンドサイン【ふせ！】 · もう一度手を下げるとゴロンと回転！",
                            "🐶 Ordre [Couché !] · Abaissez encore la main pour une Roulade !",
                            "🐶 훈련 제스처 [엎드려!] · 한 번 더 손을 내리면 구르기를 해요!");
                    break;
                case 54:
                    out[i] = pick(l, cnBanners[i],
                            "🔄 訓犬連招【打滾！】 · 皮卡丘開心 360° 翻滾起身歡呼！",
                            "🔄 Combo [Roll Over!] · Pikachu rolls 360° happily!",
                            "🔄 コンボ【ゴロン！】 · ピカチュウが楽しく一回転しました！",
                            "🔄 Combo [Roulade !] · Pikachu fait un tour complet avec joie !",
                            "🔄 콤보 [구르기!] · 피카츄가 신나게 360° 구르기를 했어요!");
                    break;
                case 55:
                    out[i] = pick(l, cnBanners[i],
                            "🐾 訓犬手勢【過來！】 · 皮卡丘飛奔跑到你面前坐好啦！",
                            "🐾 Command [Come Here!] · Pikachu trots right up to you!",
                            "🐾 ハンドサイン【おいで！】 · ピカチュウが目の前まで走ってきました！",
                            "🐾 Ordre [Viens ici !] · Pikachu accourt devant vous !",
                            "🐾 훈련 제스처 [이리 와!] · 피카츄가 눈앞으로 달려와 앉았어요!");
                    break;
                case 56: out[i] = sp[0] + " — " + mv[0] + "!"; break;
                case 57: out[i] = sp[1] + " — " + mv[1] + " / " + mv[4] + "!"; break;
                case 58: out[i] = sp[2] + " — " + mv[2] + " / " + mv[10] + "!"; break;
                case 59: out[i] = sp[3] + " — " + mv[3] + " / " + mv[11] + "!"; break;
                case 60: out[i] = sp[4] + " — " + mv[5] + "!"; break;
                case 64: out[i] = "🌊 " + mv[2] + " !!"; break;
                case 65: out[i] = "🍃 " + mv[3] + " !!"; break;
                case 66: out[i] = "☄️ " + mv[4] + " !!"; break;
                case 67: out[i] = "🔮 " + mv[5] + " !!"; break;
                default:
                    out[i] = pick(l, cnBanners[i],
                            toTraditionalBasic(cnBanners[i]),
                            "✨ Pikachu Spatial Partner XR · Interactive 6DoF & Bare-Hand Response!",
                            "✨ ピカチュウ空間パートナーXR · 6DoF＆裸手インタラクション反応中！",
                            "✨ Pikachu Partenaire XR · Interaction 6DoF & Mains Nues en cours !",
                            "✨ 피카츄 공간 파트너 XR · 6DoF & 맨손 교감 인터랙션 작동 중!");
                    break;
            }
        }
        return out;
    }

    private static String toTraditionalBasic(String s) {
        if (s == null) return "";
        return s.replace("宝可梦", "寶可夢")
                .replace("皮卡丘", "皮卡丘")
                .replace("喷火龙", "噴火龍")
                .replace("水箭龟", "水箭龜")
                .replace("超梦", "超夢")
                .replace("空间", "空間")
                .replace("伙伴", "夥伴")
                .replace("动作", "動作")
                .replace("切换", "切換")
                .replace("闪电", "閃電")
                .replace("树果", "樹果")
                .replace("喂", "餵")
                .replace("丢球", "丟球")
                .replace("捡回", "撿回")
                .replace("对战", "對戰")
                .replace("开启", "開啟")
                .replace("点", "點")
                .replace("发", "發")
                .replace("连", "連")
                .replace("转", "轉")
                .replace("欢", "歡")
                .replace("跃", "躍")
                .replace("触", "觸")
                .replace("脸颊", "臉頰")
                .replace("电", "電")
                .replace("长", "長")
                .replace("实", "實")
                .replace("时", "時")
                .replace("弹", "彈")
                .replace("轻", "輕")
                .replace("摆", "擺")
                .replace("软", "軟")
                .replace("张", "張")
                .replace("势", "勢")
                .replace("轮播", "輪播")
                .replace("测", "測")
                .replace("试", "試")
                .replace("双", "雙")
                .replace("缩", "縮")
                .replace("精灵球", "精靈球")
                .replace("认", "認")
                .replace("识", "識")
                .replace("桌", "桌")
                .replace("边", "邊")
                .replace("亲", "親")
                .replace("嘴", "嘴")
                .replace("风", "風")
                .replace("冻", "凍")
                .replace("结", "結")
                .replace("麻痹", "麻痺");
    }

    // ========================================================================
    // 4. Battle 3D Textures Localized Builders (Rematch/Exit, Switchers, Nameplates, Status, Voice)
    // ========================================================================
    public static String[] rematchCardText(int l) {
        return new String[]{
            pick(l, "🔄 再战一场", "🔄 再戰一場", "🔄 Rematch", "🔄 再戦する", "🔄 Revanche", "🔄 재대결"),
            pick(l, "满血重战 / 解锁异色宝可梦", "滿血重戰 / 解鎖異色寶可夢", "Full HP / Unlock Shiny!",
                    "全回復で再戦 / 色違い解放", "PV Max / Débloquer Chromatique", "체력 회복 / 색이 다른 포켓몬 해금")
        };
    }

    public static String[] exitBattleCardText(int l) {
        return new String[]{
            pick(l, "🏳️ 退出对战", "🏳️ 退出對戰", "🏳️ Exit Battle", "🏳️ バトル終了", "🏳️ Quitter", "🏳️ 배틀 종료"),
            pick(l, "返回日常空间陪伴", "返回日常空間陪伴", "Return to Companion Mode",
                    "日常パートナーモードへ戻る", "Retour au mode compagnon", "일상 파트너 모드로 복귀")
        };
    }

    public static String switcherPillText(int l, boolean isEnemy, int speciesIdx) {
        String prefix = isEnemy ? enemyPrefix(l) : allyPrefix(l);
        return "🔄 " + prefix + getBattleSpeciesLabels(l)[speciesIdx % 5] + " ▶";
    }

    public static String nameplateText(int l, boolean shiny, int speciesIdx) {
        String[] sp = getBattleSpeciesLabels(l);
        String name = sp[speciesIdx % 5];
        int lv = shiny ? (speciesIdx == 0 ? 55 : (speciesIdx == 4 ? 65 : 58))
                       : (speciesIdx == 0 ? 50 : (speciesIdx == 4 ? 60 : 52));
        if (!shiny) {
            return name + "  Lv." + lv;
        }
        String shinyTag = pick(l, "✨ 异色", "✨ 異色", "✨ Shiny ", "✨ 色違い", "✨ Chrom. ", "✨ 색이다른 ");
        // Strip leading emoji from species label so ✨ replaces it cleanly
        String bare = name.length() > 2 ? name.substring(name.offsetByCodePoints(0, 1)).trim() : name;
        return shinyTag + bare + "  Lv." + lv;
    }

    public static String[] statusBadgeLabels(int l) {
        return new String[]{
            pick(l, "🔥 灼伤 BRN", "🔥 灼傷 BRN", "🔥 Burn BRN", "🔥 やけど BRN", "🔥 Brûlure BRÛ", "🔥 화상 BRN"),
            pick(l, "❄️ 冰冻 FRZ", "❄️ 冰凍 FRZ", "❄️ Freeze FRZ", "❄️ こおり FRZ", "❄️ Gel GEL", "❄️ 얼음 FRZ"),
            pick(l, "⚡ 麻痹 PAR", "⚡ 麻痺 PAR", "⚡ Paralyze PAR", "⚡ まひ PAR", "⚡ Paralysie PAR", "⚡ 마비 PAR"),
            pick(l, "☠️ 中毒 PSN", "☠️ 中毒 PSN", "☠️ Poison PSN", "☠️ どく PSN", "☠️ Poison PSN", "☠️ 독 PSN")
        };
    }

    public static String idleVoiceBannerText(int l) {
        return pick(l,
                "🎙️ 语音就绪：直接喊「使用大字爆炎 / 高压水炮 / 十万伏特 / 飞叶风暴 / 流星群 / 精神强念」或「派出超梦」！",
                "🎙️ 語音就緒：直接喊「使用大字爆炎 / 高壓水炮 / 十萬伏特 / 飛葉風暴 / 流星群 / 精神強念」或「派出超夢」！",
                "🎙️ Voice Ready: Say \"Thunderbolt / Fire Blast / Hydro Pump / Leaf Storm / Draco Meteor / Psychic\"!",
                "🎙️ 音声認識OK：「10まんボルト / だいもんじ / ハイドロポンプ / リーフストーム / サイコキネシス」と叫ぼう！",
                "🎙️ Voix prête : Dites « Tonnerre / Déflagration / Hydrocanon / Tempête Verte / Draco-Météore / Psyko » !",
                "🎙️ 음성 대기 중: 「10만볼트 / 불대문자 / 하이드로펌프 / 리프스톰 / 용성군 / 사이코키네시스」라고 외치세요!");
    }

    public static String queuedVoiceBannerText(int l, String moveName) {
        return pick(l,
                "🎙️ 下一回合已语音锁定：【" + moveName + "】！",
                "🎙️ 下一回合已語音鎖定：【" + moveName + "】！",
                "🎙️ Voice Move Locked for Next Turn: [" + moveName + "]!",
                "🎙️ 次ターンの音声技ロック：【" + moveName + "】！",
                "🎙️ Attaque vocale verrouillée : [" + moveName + "] !",
                "🎙️ 다음 턴 음성 기술 예약: [" + moveName + "]!");
    }

    // ========================================================================
    // 5. Phone Companion Controller & Main Home UI Strings (6 Languages)
    // ========================================================================
    public static String headerTitle(int l) {
        return pick(l, "⚡ 皮卡丘空间伙伴 XR", "⚡ 皮卡丘空間夥伴 XR", "⚡ Pikachu XR",
                "⚡ ピカチュウ XR", "⚡ Pikachu XR", "⚡ 피카츄 XR");
    }

    public static String btnScreenshot(int l) {
        return pick(l, "📸 截图存相册", "📸 截圖存相簿", "📸 Save Shot",
                "📸 スクショ保存", "📸 Capture", "📸 스크린샷");
    }

    public static String btnCopyLog(int l) {
        return pick(l, "📋 复制日志", "📋 複製日誌", "📋 Copy Log",
                "📋 ログコピー", "📋 Copier Log", "📋 로그 복사");
    }

    public static String btnEnterMr(int l) {
        return pick(l, "🖐 切入XREAL空间MR", "🖐 切入XREAL空間MR", "🖐 Enter XREAL MR",
                "🖐 XREAL空間MRへ", "🖐 Mode MR XREAL", "🖐 XREAL 공간 MR");
    }

    public static String btnMirrorToggle(int l, boolean currentlyMirror) {
        if (currentlyMirror) {
            return pick(l, "📱 切竖屏预览", "📱 切直向預覽", "📱 Portrait View",
                    "📱 縦画面プレビュー", "📱 Mode Portrait", "📱 세로 미리보기");
        }
        return pick(l, "🪞 同屏镜像AR", "🪞 同屏鏡像AR", "🪞 Mirror AR",
                "🪞 ミラーAR横画面", "🪞 Miroir AR", "🪞 미러링 AR");
    }

    public static String btnRebind3D(int l) {
        return pick(l, "重连眼镜3D", "重連眼鏡3D", "Reconnect 3D",
                "グラス再接続", "Reconnecter 3D", "안경 3D 재연결");
    }

    public static String btnPhoneOrMirror(int l, boolean mirrorHost) {
        if (mirrorHost) {
            return pick(l, "🪞 同屏镜像直渲", "🪞 同屏鏡像直渲", "🪞 Mirror Direct",
                    "🪞 ミラー直接描画", "🪞 Miroir Direct", "🪞 미러링 직렌더");
        }
        return pick(l, "手机3D同源台", "手機3D同源台", "Phone 3D View",
                "スマホ3D表示", "Vue 3D Mobile", "폰 3D 뷰");
    }

    public static String btnGlassUi(int l) {
        return pick(l, "▼ 眼镜UI", "▼ 眼鏡UI", "▼ Glass UI",
                "▼ グラスUI", "▼ UI Lunettes", "▼ 안경 UI");
    }

    public static String btnExitAr(int l) {
        return pick(l, "🚪 退出AR", "🚪 退出AR", "🚪 Exit AR",
                "🚪 AR終了", "🚪 Quitter AR", "🚪 AR 종료");
    }

    public static String btnElectrochromic(int l, boolean preferNoEc, boolean compact) {
        if (compact) {
            return preferNoEc
                    ? pick(l, "☀️禁电致变:开", "☀️禁電致變:開", "☀️No-Dim:ON",
                            "☀️調光オフ:ON", "☀️Anti-Teinte:ON", "☀️변색방지:켜짐")
                    : pick(l, "🕶️电致变:自动", "🕶️電致變:自動", "🕶️Auto-Dim",
                            "🕶️自動調光", "🕶️Teinte Auto", "🕶️자동변색");
        }
        return preferNoEc
                ? pick(l, "☀️ 仅本作禁电致变:开启 (退场还原)", "☀️ 僅本作禁電致變:開啟 (退場還原)",
                        "☀️ Clear Lens Only Here: ON (Auto-Restore)", "☀️ 本作のみ調光オフ:ON (終了時復元)",
                        "☀️ Verres Clairs Ici: ON (Restauré)", "☀️ 이 앱만 변색방지:켜짐 (종료시 복원)")
                : pick(l, "🕶️ 仅本作禁电致变:关闭 (自动变色)", "🕶️ 僅本作禁電致變:關閉 (自動變色)",
                        "☀️ Clear Lens Only Here: OFF (Auto-Dim)", "🕶️ 本作のみ調光オフ:OFF (自動調光)",
                        "🕶️ Verres Clairs Ici: OFF (Teinte Auto)", "🕶️ 이 앱만 변색방지:꺼짐 (자동변색)");
    }

    public static String btnRenderMode(int l, int rMode) {
        if (rMode == 0) {
            return pick(l, "🕶️ 3840全宽3D", "🕶️ 3840全寬3D", "🕶️ 3840 Full 3D",
                    "🕶️ 3840フル3D", "🕶️ 3840 3D Plein", "🕶️ 3840 풀3D");
        } else if (rMode == 1) {
            return pick(l, "👓 1920半宽3D", "👓 1920半寬3D", "👓 1920 Half 3D",
                    "👓 1920ハーフ3D", "👓 1920 Demi-3D", "👓 1920 하프3D");
        }
        return pick(l, "🖥️ 1920单屏2D", "🖥️ 1920單屏2D", "🖥️ 1920 2D Mode",
                "🖥️ 1920単眼2D", "🖥️ 1920 Mode 2D", "🖥️ 1920 단일2D");
    }

    public static String[] formLabels(int l, boolean compact) {
        if (compact) {
            return new String[]{
                pick(l, "⚡雄性", "⚡雄性", "⚡Male", "⚡オス", "⚡Mâle", "⚡수컷"),
                pick(l, "💛爱心尾", "💛愛心尾", "💛Female", "💛メス", "💛Femelle", "💛하트꼬리"),
                pick(l, "✨闪光", "✨閃光", "✨Shiny", "✨色違い", "✨Chrom.", "✨색이다른"),
                pick(l, "🐉非人形兽", "🐉非人形獸", "🐉Beast", "🐉幻霊獣", "🐉Bête", "🐉정령수")
            };
        }
        return new String[]{
            pick(l, "⚡雄性闪电尾", "⚡雄性閃電尾", "⚡Male Tail", "⚡オス雷尾", "⚡Mâle Éclair", "⚡수컷 번개꼬리"),
            pick(l, "💛雌性爱心尾", "💛雌性愛心尾", "💛Heart Tail", "💛メスハート尾", "💛Queue Cœur", "💛암컷 하트꼬리"),
            pick(l, "✨闪光皮卡丘", "✨閃光皮卡丘", "✨Shiny Pika", "✨色違いピカ", "✨Chromatique", "✨색이다른 피카츄"),
            pick(l, "🐉非人形绑骨兽", "🐉非人形綁骨獸", "🐉Auto-Rig Beast", "🐉自動リグ幻獣", "🐉Bête Auto-Rig", "🐉자동리깅 정령수")
        };
    }

    public static String btnPrevAnim(int l) {
        return pick(l, "◀ 上一动作", "◀ 上一動作", "◀ Prev", "◀ 前の動作", "◀ Préc.", "◀ 이전 동작");
    }

    public static String btnNextAnim(int l) {
        return pick(l, "下一动作 ▶", "下一動作 ▶", "Next ▶", "次の動作 ▶", "Suiv. ▶", "다음 동작 ▶");
    }

    public static String btnAutoCycle(int l, boolean active) {
        return active
                ? pick(l, "⏸ 轮播中(点停)", "⏸ 輪播中(點停)", "⏸ Cycling (Stop)",
                        "⏸ 自動再生中", "⏸ Lecture Auto", "⏸ 자동재생 중")
                : pick(l, "🔄 自动轮播24", "🔄 自動輪播24", "🔄 Auto Cycle 24",
                        "🔄 24連続再生", "🔄 Cycle 24", "🔄 24동작 자동재생");
    }

    public static String btnHandStyle(int l, int mode) {
        if (mode == 0) return pick(l, "🖐 美手", "🖐 美手", "🖐 Pearl", "🖐 美手", "🖐 Main 3D", "🖐 진주손");
        if (mode == 1) return pick(l, "✨ 星珠", "✨ 星珠", "✨ Joints", "✨ 関節珠", "✨ Perles", "✨ 별구슬");
        return pick(l, "👀 裸手", "👀 裸手", "👀 Hidden", "👀 非表示", "👀 Invisible", "👀 맨손투명");
    }

    public static String btnSpatialMode(int l, boolean isSpatial) {
        return isSpatial
                ? pick(l, "🏠 空间宠物中", "🏠 空間寵物中", "🏠 Floor Pet",
                        "🏠 空間ペット中", "🏠 Mode Sol XR", "🏠 공간 펫 모드")
                : pick(l, "🎯 眼前测试台", "🎯 眼前測試台", "🎯 Eye Studio",
                        "🎯 目の前テスト", "🎯 Studio Face", "🎯 눈앞 테스트");
    }

    public static String btnSummonPalm(int l) {
        return pick(l, "🤲 唤上掌心", "🤲 喚上掌心", "🤲 To Palm",
                "🤲 手のひらへ", "🤲 Sur Paume", "🤲 손바닥 소환");
    }

    public static String btnJumpFurniture(int l) {
        return pick(l, "🦘 跳换桌椅", "🦘 跳換桌椅", "🦘 Hop Desk",
                "🦘 家具ジャンプ", "🦘 Sauter Table", "🦘 가구 점프");
    }

    public static String btnBuildFurniture(int l) {
        return pick(l, "🛋️ 建桌椅台", "🛋️ 建桌椅台", "🛋️ Set Desk",
                "🛋️ 机・椅子配置", "🛋️ Créer Table", "🛋️ 책상·의자 생성");
    }

    public static String btnHandSwitch(int l, boolean enabled, int trackedCount) {
        if (!enabled) {
            return pick(l, "✋ 手势:休眠(点开)", "✋ 手勢:休眠(點開)", "✋ Hand:OFF (Tap)",
                    "✋ 手認識:OFF(起動)", "✋ Gestes:OFF", "✋ 손인식:꺼짐(터치)");
        }
        if (trackedCount > 0) {
            return pick(l, "🖐 手势:开启(手×" + trackedCount + ")", "🖐 手勢:開啟(手×" + trackedCount + ")",
                    "🖐 Hand:ON (×" + trackedCount + ")", "🖐 手認識:ON(×" + trackedCount + ")",
                    "🖐 Gestes:ON (×" + trackedCount + ")", "🖐 손인식:켜짐(×" + trackedCount + ")");
        }
        return pick(l, "🖐 手势:开启", "🖐 手勢:開啟", "🖐 Hand:ON",
                "🖐 手認識:ON", "🖐 Gestes:ON", "🖐 손인식:켜짐");
    }

    public static String btnBattleToggle(int l, boolean battleOn, boolean compact) {
        if (battleOn) {
            return compact
                    ? pick(l, "🏳️ 退出对战", "🏳️ 退出對戰", "🏳️ Exit Battle",
                            "🏳️ 対戦終了", "🏳️ Quitter", "🏳️ 배틀 종료")
                    : pick(l, "🏳️ 退出宝可梦对战", "🏳️ 退出寶可夢對戰", "🏳️ Leave Pokémon Battle",
                            "🏳️ ポケモン対戦終了", "🏳️ Quitter Combat", "🏳️ 포켓몬 배틀 종료");
        }
        return pick(l, "⚔️ 宝可梦对战", "⚔️ 寶可夢對戰", "⚔️ Pokémon Battle",
                "⚔️ ポケモン対戦", "⚔️ Combat Pokémon", "⚔️ 포켓몬 배틀");
    }

    public static String btnPlayDrawer(int l, boolean expanded, boolean compact) {
        if (expanded) {
            return compact
                    ? pick(l, "▲ 收起", "▲ 收起", "▲ Hide", "▲ 閉じる", "▲ Fermer", "▲ 접기")
                    : pick(l, "▲ 收起玩法", "▲ 收起玩法", "▲ Hide Play", "▲ 遊びを閉じる", "▲ Masquer", "▲ 놀이 접기");
        }
        return compact
                ? pick(l, "▼ 玩法", "▼ 玩法", "▼ Play", "▼ 遊び", "▼ Jouer", "▼ 놀이")
                : pick(l, "▼ 喂食/丢球", "▼ 餵食/丟球", "▼ Feed/Fetch", "▼ きのみ/ボール", "▼ Baie/Balle", "▼ 먹이/공놀이");
    }

    public static String btnFeedFood(int l) {
        return pick(l, "🍓 喂食物", "🍓 餵食物", "🍓 Feed Berry",
                "🍓 きのみをあげる", "🍓 Donner Baie", "🍓 열매 주기");
    }

    public static String btnThrowBall(int l) {
        return pick(l, "🎾 丢球捡回", "🎾 丟球撿回", "🎾 Fetch Ball",
                "🎾 ボール投げ", "🎾 Lancer Balle", "🎾 공 던지기");
    }

    public static String allyPrefix(int l) {
        return pick(l, "我方:", "我方:", "Ally:", "味方:", "Allié:", "아군:");
    }

    public static String enemyPrefix(int l) {
        return pick(l, "对手:", "對手:", "Foe:", "相手:", "Rival:", "상대:");
    }

    public static String btnRematchShort(int l) {
        return pick(l, "🔄 再战", "🔄 再戰", "🔄 Rematch", "🔄 再戦", "🔄 Revanche", "🔄 재대결");
    }

    public static String btnLeaveShort(int l) {
        return pick(l, "🏳️ 退出", "🏳️ 退出", "🏳️ Exit", "🏳️ 終了", "🏳️ Quitter", "🏳️ 종료");
    }

    public static String[] exprLabels(int l) {
        return new String[]{
            pick(l, "🎭自动表情", "🎭自動表情", "🎭Auto", "🎭自動表情", "🎭Auto", "🎭자동표정"),
            pick(l, "😊甜萌默认", "😊甜萌預設", "😊Sweet", "😊通常笑顔", "😊Doux", "😊기본미소"),
            pick(l, "😆弯眼大笑", "😆彎眼大笑", "😆Laugh", "😆にっこり", "😆Rire", "😆활짝웃음"),
            pick(l, "😠挑眉放电", "😠挑眉放電", "😠Fierce", "😠キリッ", "😠Féroce", "😠번개눈빛"),
            pick(l, "🥺八字委屈", "🥺八字委屈", "🥺Sad", "🥺しょんぼり", "🥺Triste", "🥺시무룩"),
            pick(l, "😵紧闭晕眩", "😵緊閉暈眩", "😵Dizzy", "😵ぐるぐる", "😵Étourdi", "😵어질어질")
        };
    }

    public static String trackpadHint(int l) {
        return pick(l,
                "【 ✋ 先点上方「手势:休眠(点开)」唤醒高灵敏度双目裸手追踪 】\n"
              + "【 🐶 训犬手势：☝️伸指2秒→绕一圈=后空翻 ｜ 🤲胸前伸手心=握手 ｜ ✊握拳=坐下 】\n"
              + "【 🖐⬇️掌心下压=趴下/打滚 ｜ 👋向内招手=唤回 ｜ 单指滑触控板旋转 · 双击重抛精灵球 】",
                "【 ✋ 先點上方「手勢:休眠(點開)」喚醒高靈敏度雙目裸手追蹤 】\n"
              + "【 🐶 訓犬手勢：☝️伸指2秒→繞一圈=後空翻 ｜ 🤲胸前伸手心=握手 ｜ ✊握拳=坐下 】\n"
              + "【 🖐⬇️掌心下壓=趴下/打滾 ｜ 👋向內招手=喚回 ｜ 單指滑觸控板旋轉 · 雙擊重拋精靈球 】",
                "[ ✋ Tap 'Hand:OFF' above to wake high-sensitivity stereo bare-hand tracking ]\n"
              + "[ 🐶 Tricks: ☝️Hold 2s + Circle = Backflip | 🤲Palm out = Shake Paw | ✊Fist = Sit ]\n"
              + "[ 🖐⬇️Press palm down = Lie/Roll | 👋Wave in = Come | Drag pad to rotate · Double-tap reset ]",
                "【 ✋ 上の「手認識:OFF」をタップして高精度ハンドトラッキングを起動 】\n"
              + "【 🐶 ハンドサイン：☝️指2秒→円を描く=バク宙 ｜ 🤲手のひら=お手 ｜ ✊グー=おすわり 】\n"
              + "【 🖐⬇️手を下げる=ふせ/ゴロン ｜ 👋手招き=おいで ｜ スワイプで回転・ダブルタップで再召喚 】",
                "[ ✋ Touchez « Gestes:OFF » ci-dessus pour activer le suivi des mains 3D ]\n"
              + "[ 🐶 Tours : ☝️Doigt 2s + Cercle = Salto | 🤲Paume = Donne la patte | ✊Poing = Assis ]\n"
              + "[ 🖐⬇️Main vers le bas = Couché/Roulade | Glissez pour tourner · Double-tap Poké Ball ]",
                "【 ✋ 상단 「손인식:꺼짐」을 눌러 고감도 양안 맨손 트래킹을 깨우세요 】\n"
              + "【 🐶 훈련 제스처: ☝️2초 유지 후 원 그리기=백플립 ｜ 🤲손바닥=손! ｜ ✊주먹=앉아 】\n"
              + "【 🖐⬇️손바닥 내리기=엎드려/구르기 ｜ 👋손짓=이리 와 ｜ 드래그 회전 · 더블탭 재소환 】");
    }

    public static String monoTouchHint(int l) {
        return pick(l, "  （单指旋转/抚摸 · 双指缩放）", "  （單指旋轉/撫摸 · 雙指縮放）",
                "  (1-Finger Rotate/Pet · Pinch Zoom)", "  （1本指で回転・なでる / ピンチ拡縮）",
                "  (1 doigt tourner/caresser · Pincer zoomer)", "  (한 손가락 회전/쓰다듬기 · 두 손가락 줌)");
    }

    // ========================================================================
    // 6. Screenshot, Diagnostics, XREAL One Dialog & Voice Status Strings
    // ========================================================================
    public static String screenshotSavedToast(int l, String modeTag, String path) {
        return pick(l,
                "📸 已自动保存到系统相册 (" + modeTag + ")\n" + path,
                "📸 已自動儲存到系統相簿 (" + modeTag + ")\n" + path,
                "📸 Auto-saved screenshot to Gallery (" + modeTag + ")\n" + path,
                "📸 アルバムに自動保存しました (" + modeTag + ")\n" + path,
                "📸 Capture enregistrée dans la Galerie (" + modeTag + ")\n" + path,
                "📸 갤러리에 자동 저장되었습니다 (" + modeTag + ")\n" + path);
    }

    public static String screenshotFailedToast(int l) {
        return pick(l,
                "⚠️ 截图保存失败，请点击「📋 复制日志」查看原因",
                "⚠️ 截圖儲存失敗，請點擊「📋 複製日誌」查看原因",
                "⚠️ Screenshot failed — tap [📋 Copy Log] for details",
                "⚠️ スクショ保存失敗：「📋 ログコピー」で確認してください",
                "⚠️ Échec de capture — touchez [📋 Copier Log]",
                "⚠️ 스크린샷 저장 실패 — 「📋 로그 복사」를 확인하세요");
    }

    public static String diagCopiedToast(int l, boolean ok) {
        if (!ok) {
            return pick(l, "⚠️ 剪贴板不可用", "⚠️ 剪貼簿不可用", "⚠️ Clipboard unavailable",
                    "⚠️ クリップボード利用不可", "⚠️ Presse-papiers indisponible", "⚠️ 클립보드 사용 불가");
        }
        return pick(l,
                "✅ 完整报错与诊断日志已复制到剪贴板，可直接粘贴发送！",
                "✅ 完整報錯與診斷日誌已複製到剪貼簿，可直接貼上傳送！",
                "✅ Error & diagnostic log copied to Clipboard — ready to paste!",
                "✅ エラー＆診断ログをコピーしました！そのまま貼り付けて送信できます",
                "✅ Journal d'erreurs et diagnostic copié dans le presse-papiers !",
                "✅ 오류 및 진단 로그가 클립보드에 복사되었습니다! 바로 붙여넣기 하세요");
    }

    public static String diagDialogTitle(int l) {
        return pick(l, "📋 皮卡丘 XR 报错与全链路诊断日志", "📋 皮卡丘 XR 報錯與全鏈路診斷日誌",
                "📋 Pikachu XR Error & Diagnostic Log", "📋 ピカチュウXR エラー＆診断ログ",
                "📋 Journal Diagnostic Pikachu XR", "📋 피카츄 XR 오류 및 진단 로그");
    }

    public static String diagCopyFullBtn(int l) {
        return pick(l, "复制完整日志", "複製完整日誌", "Copy Full Log",
                "全ログをコピー", "Copier Tout", "전체 로그 복사");
    }

    public static String diagCopyErrBtn(int l) {
        return pick(l, "仅复制报错摘要", "僅複製報錯摘要", "Copy Errors Only",
                "エラー要約のみ", "Erreurs Seules", "오류 요약만 복사");
    }

    public static String closeLabel(int l) {
        return pick(l, "关闭", "關閉", "Close", "閉じる", "Fermer", "닫기");
    }

    public static String xrealOneDialogTitle(int l) {
        return pick(l, "👓 已识别 XREAL One / X1 空间芯片眼镜", "👓 已識別 XREAL One / X1 空間晶片眼鏡",
                "👓 XREAL One / X1 Spatial Glasses Detected", "👓 XREAL One / X1チップ搭載グラスを検出",
                "👓 Lunettes XREAL One / Puce X1 Détectées", "👓 XREAL One / X1 칩 글래스 감지됨");
    }

    public static String xrealOneDialogMsg(int l, String reason) {
        return pick(l,
                "已自动释放旧版 USB MCU 锁（" + reason + "），眼镜内置 X1 原生 3DoF 悬停与机身菜单保持完全可用！\n\n"
              + "• 默认 2D 空间悬停模式：点选【🖥️ 1920单屏2D】即插即用；\n"
              + "• 长按眼镜快捷键切 3D 模式后：点选【🕶️ 3840全宽3D】或【👓 1920半宽3D】。",
                "已自動釋放舊版 USB MCU 鎖（" + reason + "），眼鏡內建 X1 原生 3DoF 懸停與機身選單保持完全可用！\n\n"
              + "• 預設 2D 空間懸停模式：點選【🖥️ 1920單屏2D】即插即用；\n"
              + "• 長按眼鏡快捷鍵切 3D 模式後：點選【🕶️ 3840全寬3D】或【👓 1920半寬3D】。",
                "Released legacy USB MCU lock (" + reason + ") so built-in X1 3DoF & OSD menu stay unlocked!\n\n"
              + "• For default X1 2D Anchor mode: tap [🖥️ 1920 2D Mode];\n"
              + "• After switching glasses to 3D mode: tap [🕶️ 3840 Full 3D] or [👓 1920 Half 3D].",
                "旧USB MCUロックを自動解放しました（" + reason + "）。内蔵X1チップの3DoF固定と本体メニューがそのまま使えます！\n\n"
              + "• 標準2D空間モード時：【🖥️ 1920単眼2D】を選択；\n"
              + "• グラス側で3D切替後：【🕶️ 3840フル3D】または【👓 1920ハーフ3D】を選択。",
                "Verrou USB MCU libéré (" + reason + ") pour préserver le 3DoF natif X1 et le menu OSD !\n\n"
              + "• En mode 2D X1 par défaut : choisissez [🖥️ 1920 Mode 2D] ;\n"
              + "• Après passage en mode 3D sur les lunettes : [🕶️ 3840 3D Plein] ou [👓 1920 Demi-3D].",
                "구형 USB MCU 잠금을 해제하여(" + reason + ") 내장 X1 3DoF 및 안경 메뉴를 그대로 사용할 수 있습니다!\n\n"
              + "• 기본 2D 공간 모드: [🖥️ 1920 단일2D] 선택;\n"
              + "• 안경 버튼으로 3D 전환 후: [🕶️ 3840 풀3D] 또는 [👓 1920 하프3D] 선택.");
    }

    public static String voiceStandby(int l) {
        return pick(l, "🎙️ 语音待机（进入对战自动开启语音识别）", "🎙️ 語音待機（進入對戰自動開啟語音識別）",
                "🎙️ Voice Standby (Auto-starts in Battle)", "🎙️ 音声待機中（バトル開始で自動オン）",
                "🎙️ Voix en veille (Auto en combat)", "🎙️ 음성 대기 (배틀 시 자동 시작)");
    }

    public static String voiceNeedMicPerm(int l) {
        return pick(l, "🎙️ 请授予麦克风权限以启用语音喊招！（也可手势点击技能）",
                "🎙️ 請授予麥克風權限以啟用語音喊招！（也可手勢點擊技能）",
                "🎙️ Grant Microphone permission for voice moves! (Hand/touch cards ready)",
                "🎙️ マイク権限を許可すると声で技を出せます！（カードタップも可）",
                "🎙️ Autorisez le micro pour les commandes vocales !",
                "🎙️ 음성 기술을 쓰려면 마이크 권한을 허용하세요!");
    }

    public static String voiceListeningPrompt(int l) {
        return idleVoiceBannerText(l);
    }

    public static String voiceReconnecting(int l) {
        return pick(l, "🎙️ 语音服务重连中（手势点击技能始终可用）", "🎙️ 語音服務重連中（手勢點擊技能始終可用）",
                "🎙️ Voice reconnecting (Tap/gesture move cards anytime)", "🎙️ 音声認識を再接続中（カードタップは常時有効）",
                "🎙️ Reconnexion vocale (Cartes tactiles actives)", "🎙️ 음성 서비스 재연결 중 (카드 터치 가능)");
    }

    public static String voiceRecognized(int l, String spoken, String targetLabel) {
        return pick(l,
                "🎙️ 已识别「" + spoken + "」→ " + targetLabel,
                "🎙️ 已識別「" + spoken + "」→ " + targetLabel,
                "🎙️ Heard \"" + spoken + "\" → " + targetLabel,
                "🎙️ 認識「" + spoken + "」→ " + targetLabel,
                "🎙️ Reconnu « " + spoken + " » → " + targetLabel,
                "🎙️ 인식됨 「" + spoken + "」 → " + targetLabel);
    }

    /**
     * Translates native C++ status_line telemetry strings dynamically into the active language.
     */
    public static String localizeNativeStatus(String raw, int l) {
        if (raw == null || l == LANG_ZH_CN) return raw != null ? raw : "";
        if (l == LANG_ZH_TW) return toTraditionalBasic(raw);

        String s = raw;
        // Replace species & form names
        String[] sp = getBattleSpeciesLabels(l);
        s = s.replace("皮卡丘", sp[0].substring(sp[0].offsetByCodePoints(0, 1)))
             .replace("喷火龙", sp[1].substring(sp[1].offsetByCodePoints(0, 1)))
             .replace("水箭龟", sp[2].substring(sp[2].offsetByCodePoints(0, 1)))
             .replace("妙蛙花", sp[3].substring(sp[3].offsetByCodePoints(0, 1)))
             .replace("超梦",   sp[4].substring(sp[4].offsetByCodePoints(0, 1)));

        s = s.replace("🎯眼前测试台", pick(l, "", "", "🎯EyeStudio", "🎯目の前", "🎯Studio", "🎯눈앞모드"))
             .replace("🏠地面巡游",   pick(l, "", "", "🏠FloorRoam", "🏠床さんぽ", "🏠Sol", "🏠바닥산책"))
             .replace("🪑椅/床巡游",  pick(l, "", "", "🪑Chair/Bed", "🪑椅子/ベッド", "🪑Chaise", "🪑의자/침대"))
             .replace("🖥️桌面巡游",   pick(l, "", "", "🖥️DeskRoam", "🖥️机の上", "🖥️Bureau", "🖥️책상위"))
             .replace("🔴精灵球落地中", pick(l, "", "", "🔴PokéBallDrop", "🔴ボール召喚", "🔴PokéBall", "🔴몬스터볼"))
             .replace("🤲手掌心兜风中", pick(l, "", "", "🤲OnPalm", "🤲手のひら", "🤲SurPaume", "🤲손바닥위"))
             .replace("🦘空间跨台跳跃", pick(l, "", "", "🦘SurfaceHop", "🦘ジャンプ", "🦘Saut", "🦘점프중"))
             .replace("🎾狂奔追球中", pick(l, "", "", "🎾ChasingBall", "🎾ボール追跡", "🎾CourseBalle", "🎾공추적중"))
             .replace("🎾抱球跑回中", pick(l, "", "", "🎾ReturningBall", "🎾持ち帰り中", "🎾RetourBalle", "🎾공가져오는중"))
             .replace("🎾双手献球中", pick(l, "", "", "🎾OfferingBall", "🎾ボールどうぞ", "🎾OffreBalle", "🎾공전달중"))
             .replace("雄性闪电尾", pick(l, "", "", "Male", "オス", "Mâle", "수컷"))
             .replace("雌性爱心尾", pick(l, "", "", "Female", "メス", "Femelle", "암컷"))
             .replace("闪光异色",   pick(l, "", "", "Shiny", "色違い", "Chrom.", "색이다른"))
             .replace("非人形绑骨兽", pick(l, "", "", "Beast", "幻霊獣", "Bête", "정령수"))
             .replace("6DoF:稳", pick(l, "", "", "6DoF:OK", "6DoF:安定", "6DoF:OK", "6DoF:안정"))
             .replace("6DoF:待", pick(l, "", "", "6DoF:Wait", "6DoF:待機", "6DoF:Att.", "6DoF:대기"))
             .replace("🖐手势:开启(手:", pick(l, "", "", "🖐Hand:ON(", "🖐手:ON(", "🖐Main:ON(", "🖐손:켜짐("))
             .replace("✋手势:休眠(点击上方开关)", pick(l, "", "", "✋Hand:OFF", "✋手認識:OFF", "✋Gestes:OFF", "✋손인식:꺼짐"))
             .replace("✋手势:休眠(点开)", pick(l, "", "", "✋Hand:OFF", "✋手認識:OFF", "✋Gestes:OFF", "✋손인식:꺼짐"))
             .replace("正在初始化皮卡丘 48 骨骼空间引擎...", pick(l, "", "", "Initializing 48-Bone Pikachu XR Engine...", "48ボーンXRエンジン初期化中...", "Initialisation moteur XR 48 os...", "48본 XR 엔진 초기화 중..."))
             .replace("手机触控 + 3DoF 模式 (未检测到 Nebula 空间服务)", pick(l, "", "", "Touch + 3DoF Mode (Nebula not detected)", "タッチ+3DoFモード", "Mode Tactile + 3DoF", "터치 + 3DoF 모드"))
             .replace("双目 3D SBS 已激活 | 正在唤醒眼镜双目手势相机...", pick(l, "", "", "Stereo 3D SBS Active | Waking stereo cameras...", "3D SBS起動 | カメラ起動中...", "3D SBS actif | Caméras...", "3D SBS 활성화 | 카메라 깨우는 중..."));
        return s;
    }
}
