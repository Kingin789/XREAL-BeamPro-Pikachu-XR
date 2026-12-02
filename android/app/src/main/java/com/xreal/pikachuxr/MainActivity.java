package com.xreal.pikachuxr;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DisplayManager;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * Primary Launcher & Native 3D Mono Test Studio (when unplugged from glasses).
 * Automatically routes to Dual-Display XREAL 6DoF Bare-Hand MR whenever glasses are connected!
 */
public class MainActivity extends Activity implements GLSurfaceView.Renderer {

    private FrameLayout mRoot;
    private View mTopOverlay;
    private View mBotPanel;
    private int mBuiltLang = -1;
    private GLSurfaceView mGlView;
    private DisplayManager mDisplayManager;
    private final Handler mUiHandler = new Handler(Looper.getMainLooper());
    private TextView mHudTitle;
    private Button mHandSwitchBtn;
    private Button mEcOptionBtn;
    private Button mHomeBattleBtn;
    private HorizontalScrollView mMonoBattleScroll;
    private Button mMonoPlayerSpecBtn;
    private Button mMonoEnemySpecBtn;
    private final Button[] mMonoMoveBtns = new Button[4];
    private int mSurfaceW = 1080;
    private int mSurfaceH = 1920;
    private float mLastX = 0f, mLastY = 0f, mPinchSpan = 0f;
    private boolean mForcePhone3D = false;
    private boolean mMirrorGlassMode = false;
    private Button mMirrorToggleBtn;

    private final DisplayManager.DisplayListener mDisplayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {
            if (!mForcePhone3D && PikaEntryActivity.hasExternalXrealDisplay(MainActivity.this)) {
                PikaEntryActivity.dispatchNativeMrDualDisplay(MainActivity.this, getIntent(), PikaNative.getServiceParamsCached());
                finish();
            }
        }
        @Override public void onDisplayRemoved(int displayId) {}
        @Override public void onDisplayChanged(int displayId) {}
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        PikaDiagnostics.installCrashGuard(this);
        PikaNative.injectHexagonDspEnv(this);
        PikaNative.ensureLoaded(this);
        PikaNative.prewarmAudioAsync(this);

        super.onCreate(savedInstanceState);

        Intent launchIntent = getIntent();
        String serviceParams = PikaNative.extractServiceParamsFromIntent(launchIntent);
        mForcePhone3D = (launchIntent != null) && launchIntent.getBooleanExtra("force_phone_3d", false);
        boolean forceMr = (launchIntent != null) && launchIntent.getBooleanExtra("force_mr_mode", false);
        mMirrorGlassMode = ((launchIntent != null) && launchIntent.getBooleanExtra("mirror_glass_mode", false))
                || (!PikaEntryActivity.hasExternalXrealDisplay(this) && PikaEntryActivity.isMirrorOnlyGlassHost(this));

        if (!serviceParams.isEmpty()) {
            PikaNative.setServiceParamsCached(serviceParams);
        } else if (launchIntent != null && Intent.ACTION_MAIN.equals(launchIntent.getAction())) {
            PikaNative.setServiceParamsCached("");
        }

        if (!mForcePhone3D && (!serviceParams.isEmpty()
                || forceMr
                || PikaEntryActivity.hasExternalXrealDisplay(this))) {
            PikaEntryActivity.dispatchNativeMrDualDisplay(this, launchIntent, serviceParams);
            finish();
            overridePendingTransition(0, 0);
            return;
        }

        requestWindowFeature(Window.FEATURE_NO_TITLE);
        Window w = getWindow();
        if (w != null) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                    | WindowManager.LayoutParams.FLAG_FULLSCREEN);
            w.getDecorView().setBackgroundColor(Color.BLACK);
        }
        applyMirrorGlassModeState();

        mRoot = new FrameLayout(this);
        mRoot.setBackgroundColor(Color.BLACK);

        mGlView = new GLSurfaceView(this);
        mGlView.setEGLContextClientVersion(3);
        mGlView.setEGLConfigChooser(8, 8, 8, 8, 24, 8);
        mGlView.setRenderer(this);
        mGlView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);

        mGlView.setOnTouchListener((v, ev) -> {
            if (!PikaNative.isLoaded()) return true;
            float vw = Math.max(1f, v.getWidth());
            float vh = Math.max(1f, v.getHeight());
            int cnt = ev.getPointerCount();
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_POINTER_DOWN && cnt >= 2) {
                mPinchSpan = (float) Math.hypot(ev.getX(0) - ev.getX(1), ev.getY(0) - ev.getY(1));
                return true;
            }
            if (act == MotionEvent.ACTION_MOVE && cnt >= 2) {
                float span = (float) Math.hypot(ev.getX(0) - ev.getX(1), ev.getY(0) - ev.getY(1));
                if (mPinchSpan > 12f && span > 12f) {
                    PikaNative.nativeAdjustScale(span / mPinchSpan);
                    mPinchSpan = span;
                }
                return true;
            }
            float nx = (ev.getX() / vw) * 2f - 1f;
            float ny = 1f - (ev.getY() / vh) * 2f;
            if (act == MotionEvent.ACTION_DOWN) {
                mLastX = ev.getX();
                mLastY = ev.getY();
                PikaNative.nativeOnTouchpad(0, nx, ny, 0f, 0f);
            } else if (act == MotionEvent.ACTION_MOVE) {
                float dx = (ev.getX() - mLastX) / vw;
                float dy = (ev.getY() - mLastY) / vh;
                mLastX = ev.getX();
                mLastY = ev.getY();
                PikaNative.nativeOnTouchpad(2, nx, ny, dx, dy);
            } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                PikaNative.nativeOnTouchpad(1, nx, ny, 0f, 0f);
            }
            return true;
        });

        mRoot.addView(mGlView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        rebuildOverlays();
        setContentView(mRoot);

        mDisplayManager = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (mDisplayManager != null) {
            mDisplayManager.registerDisplayListener(mDisplayListener, mUiHandler);
        }
    }

    private void rebuildOverlays() {
        if (mRoot == null) return;
        if (mTopOverlay != null) {
            mRoot.removeView(mTopOverlay);
            mTopOverlay = null;
        }
        if (mBotPanel != null) {
            mRoot.removeView(mBotPanel);
            mBotPanel = null;
        }
        final int lang = PikaI18n.getLang(this);
        mBuiltLang = lang;

        // Top Overlay Bar (Always-visible MR Switch + Language 🌐 + Auto-Save Screenshot 📸 + Copy Log 📋)
        LinearLayout topOverlay = new LinearLayout(this);
        topOverlay.setOrientation(LinearLayout.VERTICAL);
        topOverlay.setPadding(dp(12), dp(20), dp(12), dp(8));

        LinearLayout quickRow = new LinearLayout(this);
        quickRow.setOrientation(LinearLayout.HORIZONTAL);
        quickRow.setGravity(Gravity.CENTER_VERTICAL);
        quickRow.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34)));

        Button mrBtn = makePill(PikaI18n.btnEnterMr(lang), "#FFE047", "#3A2808");
        LinearLayout.LayoutParams mrLpTop = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
        mrBtn.setLayoutParams(mrLpTop);
        mrBtn.setOnClickListener(v -> {
            Intent mr = new Intent();
            mr.putExtra("force_mr_mode", true);
            PikaEntryActivity.dispatchNativeMrDualDisplay(MainActivity.this, mr, PikaNative.getServiceParamsCached());
            finish();
        });
        quickRow.addView(mrBtn);

        Button langBtn = makePill(PikaI18n.LANG_PILL_LABELS[lang], "#FFE066", "#2A2210");
        LinearLayout.LayoutParams lgLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT);
        lgLp.leftMargin = dp(5);
        langBtn.setLayoutParams(lgLp);
        langBtn.setOnClickListener(v -> PikaI18n.showLanguageDialog(MainActivity.this, this::rebuildOverlays));
        quickRow.addView(langBtn);

        Button shotBtn = makePill(PikaI18n.btnScreenshot(lang), "#FF8AD8", "#2E1428");
        LinearLayout.LayoutParams shLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT);
        shLp.leftMargin = dp(5);
        shotBtn.setLayoutParams(shLp);
        shotBtn.setOnClickListener(v -> PikaScreenshotHelper.captureFromMain(MainActivity.this, mRoot));
        quickRow.addView(shotBtn);

        Button diagBtn = makePill(PikaI18n.btnCopyLog(lang), "#58F2FF", "#102432");
        LinearLayout.LayoutParams dgLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT);
        dgLp.leftMargin = dp(5);
        diagBtn.setLayoutParams(dgLp);
        diagBtn.setOnClickListener(v -> PikaDiagnostics.copyAndShowDialog(MainActivity.this));
        quickRow.addView(diagBtn);
        topOverlay.addView(quickRow);

        HorizontalScrollView row1Scroll = new HorizontalScrollView(this);
        row1Scroll.setHorizontalScrollBarEnabled(false);
        LinearLayout.LayoutParams r1sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34));
        r1sLp.topMargin = dp(6);
        row1Scroll.setLayoutParams(r1sLp);

        LinearLayout row1 = new LinearLayout(this);
        row1.setOrientation(LinearLayout.HORIZONTAL);

        mMirrorToggleBtn = makePill(PikaI18n.btnMirrorToggle(lang, mMirrorGlassMode), "#52FA9E", "#122E22");
        mMirrorToggleBtn.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34)));
        mMirrorToggleBtn.setOnClickListener(v -> {
            mMirrorGlassMode = !mMirrorGlassMode;
            applyMirrorGlassModeState();
            updateHudLabel();
        });
        row1.addView(mMirrorToggleBtn);

        String[] forms = PikaI18n.formLabels(lang, true);
        for (int f = 0; f < 4; f++) {
            final int fid = f;
            Button fb = makePill(forms[f], f == 3 ? "#48E8FF" : "#FFD256", "#1C1528");
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
            lp.leftMargin = dp(5);
            fb.setLayoutParams(lp);
            fb.setOnClickListener(v -> {
                PikaNative.nativeSetCharacterForm(fid);
                PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | fid);
                updateHudLabel();
            });
            row1.addView(fb);
        }

        row1Scroll.addView(row1);
        topOverlay.addView(row1Scroll);

        HorizontalScrollView row2Scroll = new HorizontalScrollView(this);
        row2Scroll.setHorizontalScrollBarEnabled(false);
        LinearLayout.LayoutParams r2sLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34));
        r2sLp.topMargin = dp(6);
        row2Scroll.setLayoutParams(r2sLp);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);

        final LinearLayout playDrawer = new LinearLayout(this);
        playDrawer.setOrientation(LinearLayout.HORIZONTAL);
        playDrawer.setVisibility(View.GONE);

        final Button triBtn = makePill(PikaI18n.btnPlayDrawer(lang, false, true), "#FFE066", "#2B2210");

        mHandSwitchBtn = makePill(PikaI18n.btnHandSwitch(lang, false, 0), "#68B8A8", "#11182B");
        mHandSwitchBtn.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34)));
        mHandSwitchBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            boolean curOn = PikaNative.nativeIsHandTrackingEnabled();
            if (!curOn && android.os.Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(android.Manifest.permission.CAMERA)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.CAMERA}, 2002);
            }
            boolean nextOn = !curOn;
            PikaNative.nativeSetHandTrackingEnabled(nextOn);
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | (nextOn ? 6 : 3));
            if (nextOn && PikaEntryActivity.hasExternalXrealDisplay(MainActivity.this)) {
                Intent mr = new Intent();
                mr.putExtra("force_mr_mode", true);
                PikaEntryActivity.dispatchNativeMrDualDisplay(MainActivity.this, mr, PikaNative.getServiceParamsCached());
                finish();
                return;
            }
            updateHudLabel();
        });
        row2.addView(mHandSwitchBtn);

        mEcOptionBtn = makePill(PikaI18n.btnElectrochromic(lang, PikaNative.isPreferNoElectrochromic(this), true), "#FFE258", "#2B2410");
        LinearLayout.LayoutParams ecLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        ecLp.leftMargin = dp(6);
        mEcOptionBtn.setLayoutParams(ecLp);
        mEcOptionBtn.setOnClickListener(v -> {
            boolean nextNoEc = !PikaNative.isPreferNoElectrochromic(MainActivity.this);
            PikaNative.setPreferNoElectrochromic(MainActivity.this, nextNoEc);
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | (nextNoEc ? 6 : 3));
            updateHudLabel();
        });
        row2.addView(mEcOptionBtn);

        mHomeBattleBtn = makePill(PikaI18n.btnBattleToggle(lang, false, true), "#FF7838", "#3B150E");
        LinearLayout.LayoutParams hbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        hbLp.leftMargin = dp(6);
        mHomeBattleBtn.setLayoutParams(hbLp);
        mHomeBattleBtn.setOnClickListener(v -> {
            if (android.os.Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO}, 2001);
            }
            PikaNative.nativeTriggerUiAction(213);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText(PikaI18n.btnPlayDrawer(PikaI18n.getLang(MainActivity.this), false, true));
            updateHudLabel();
        });
        row2.addView(mHomeBattleBtn);

        LinearLayout.LayoutParams triLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        triLp.leftMargin = dp(8);
        triBtn.setLayoutParams(triLp);
        triBtn.setOnClickListener(v -> {
            boolean openNow = (playDrawer.getVisibility() != View.VISIBLE);
            playDrawer.setVisibility(openNow ? View.VISIBLE : View.GONE);
            triBtn.setText(PikaI18n.btnPlayDrawer(PikaI18n.getLang(MainActivity.this), openNow, true));
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });
        row2.addView(triBtn);

        Button feedBtn = makePill(PikaI18n.btnFeedFood(lang), "#FF85A8", "#2E1524");
        LinearLayout.LayoutParams fdLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        fdLp.leftMargin = dp(8);
        feedBtn.setLayoutParams(fdLp);
        feedBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(5);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText(PikaI18n.btnPlayDrawer(PikaI18n.getLang(MainActivity.this), false, true));
            PikaNative.dispatchFeedback(getApplicationContext(), (5 << 8) | 10);
            updateHudLabel();
        });
        playDrawer.addView(feedBtn);

        Button battleBtn = makePill(PikaI18n.btnBattleToggle(lang, false, true), "#FF7838", "#301510");
        LinearLayout.LayoutParams btLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        btLp.leftMargin = dp(8);
        battleBtn.setLayoutParams(btLp);
        battleBtn.setOnClickListener(v -> {
            if (android.os.Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO}, 2001);
            }
            PikaNative.nativeTriggerUiAction(213);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText(PikaI18n.btnPlayDrawer(PikaI18n.getLang(MainActivity.this), false, true));
            updateHudLabel();
        });
        playDrawer.addView(battleBtn);

        Button fetchBtn = makePill(PikaI18n.btnThrowBall(lang), "#FFE047", "#36280A");
        LinearLayout.LayoutParams fbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        fbLp.leftMargin = dp(8);
        fetchBtn.setLayoutParams(fbLp);
        fetchBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(203);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText(PikaI18n.btnPlayDrawer(PikaI18n.getLang(MainActivity.this), false, true));
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 8);
            updateHudLabel();
        });
        playDrawer.addView(fetchBtn);
        row2.addView(playDrawer);
        row2Scroll.addView(row2);
        topOverlay.addView(row2Scroll);

        mMonoBattleScroll = new HorizontalScrollView(this);
        mMonoBattleScroll.setHorizontalScrollBarEnabled(false);
        mMonoBattleScroll.setVisibility(View.GONE);
        LinearLayout.LayoutParams mbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        mbLp.topMargin = dp(6);
        mMonoBattleScroll.setLayoutParams(mbLp);

        LinearLayout monoBattleRow = new LinearLayout(this);
        monoBattleRow.setOrientation(LinearLayout.HORIZONTAL);

        String[] spLabels = PikaI18n.getBattleSpeciesLabels(lang);
        mMonoPlayerSpecBtn = makePill("🔄" + PikaI18n.allyPrefix(lang) + spLabels[0], "#FFE047", "#2A200A");
        mMonoPlayerSpecBtn.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34)));
        mMonoPlayerSpecBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(214);
            updateHudLabel();
        });
        monoBattleRow.addView(mMonoPlayerSpecBtn);

        mMonoEnemySpecBtn = makePill("🔄" + PikaI18n.enemyPrefix(lang) + spLabels[1], "#FF7838", "#2E150A");
        LinearLayout.LayoutParams esLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        esLp.leftMargin = dp(5);
        mMonoEnemySpecBtn.setLayoutParams(esLp);
        mMonoEnemySpecBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(215);
            updateHudLabel();
        });
        monoBattleRow.addView(mMonoEnemySpecBtn);

        String[] allMoves = PikaI18n.getBattleMoveShortLabels(lang);
        int[] initMids = {0, 6, 7, 5};
        String[] mvStroke = {"#FFE042", "#8CF0FF", "#D8E4F8", "#FF58D8"};
        for (int mi = 0; mi < 4; mi++) {
            final int mIdx = mi;
            Button mb = makePill(allMoves[initMids[mi]], mvStroke[mi], "#241628");
            mMonoMoveBtns[mi] = mb;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
            lp.leftMargin = dp(5);
            mb.setLayoutParams(lp);
            mb.setOnClickListener(v -> {
                PikaNative.nativeUseBattleMove(mIdx);
                updateHudLabel();
            });
            monoBattleRow.addView(mb);
        }

        Button rematchBtn = makePill(PikaI18n.btnRematchShort(lang), "#4EF89E", "#103322");
        LinearLayout.LayoutParams rmLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        rmLp.leftMargin = dp(5);
        rematchBtn.setLayoutParams(rmLp);
        rematchBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(212);
            updateHudLabel();
        });
        monoBattleRow.addView(rematchBtn);

        Button exitBattleBtn = makePill(PikaI18n.btnLeaveShort(lang), "#FF8FA8", "#321420");
        LinearLayout.LayoutParams exLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        exLp.leftMargin = dp(5);
        exitBattleBtn.setLayoutParams(exLp);
        exitBattleBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(211);
            updateHudLabel();
        });
        monoBattleRow.addView(exitBattleBtn);

        mMonoBattleScroll.addView(monoBattleRow);
        topOverlay.addView(mMonoBattleScroll);

        mHudTitle = new TextView(this);
        mHudTitle.setTextColor(Color.parseColor("#FFF0A6"));
        mHudTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        mHudTitle.setTypeface(Typeface.DEFAULT_BOLD);
        mHudTitle.setPadding(dp(4), dp(6), dp(4), 0);
        topOverlay.addView(mHudTitle);

        mTopOverlay = topOverlay;
        mRoot.addView(topOverlay, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));

        // Bottom 24-Action Horizontal Ribbon
        LinearLayout botPanel = new LinearLayout(this);
        botPanel.setOrientation(LinearLayout.VERTICAL);
        botPanel.setPadding(dp(10), dp(6), dp(10), dp(16));

        HorizontalScrollView hsv = new HorizontalScrollView(this);
        hsv.setHorizontalScrollBarEnabled(false);
        LinearLayout ribbon = new LinearLayout(this);
        ribbon.setOrientation(LinearLayout.HORIZONTAL);
        String[] shortActions = PikaI18n.getShortActionLabels(lang);
        for (int i = 0; i < 24; i++) {
            final int aidx = i;
            Button ab = makePill(shortActions[i], "#FFD858", "#1E162C");
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(36));
            lp.rightMargin = dp(6);
            ab.setLayoutParams(lp);
            ab.setOnClickListener(v -> {
                PikaNative.nativePlayAnim(aidx);
                int sfx = (aidx == 5 || aidx == 9) ? 6 : (aidx == 10 ? 5 : 1);
                PikaNative.dispatchFeedback(getApplicationContext(), (sfx << 8) | aidx);
                updateHudLabel();
            });
            ribbon.addView(ab);
        }
        hsv.addView(ribbon);
        botPanel.addView(hsv);

        mBotPanel = botPanel;
        mRoot.addView(botPanel, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));

        updateHudLabel();
    }

    private void updateHudLabel() {
        if (mHudTitle == null || !PikaNative.isLoaded()) return;
        final int lang = PikaI18n.getLang(this);
        boolean handOn = PikaNative.nativeIsHandTrackingEnabled();
        int handCnt = handOn ? PikaNative.nativeGetTrackedHandCount() : 0;
        if (mHandSwitchBtn != null) {
            mHandSwitchBtn.setText(PikaI18n.btnHandSwitch(lang, handOn, handCnt));
            GradientDrawable gbg = new GradientDrawable();
            gbg.setColor(Color.parseColor(handOn ? "#143832" : "#11182B"));
            gbg.setCornerRadius(dp(16));
            gbg.setStroke(dp(handOn ? 2 : 1), Color.parseColor(handOn ? "#58FFD0" : "#68B8A8"));
            mHandSwitchBtn.setBackground(gbg);
        }
        if (mEcOptionBtn != null) {
            boolean noEc = PikaNative.isPreferNoElectrochromic(this);
            mEcOptionBtn.setText(PikaI18n.btnElectrochromic(lang, noEc, true));
            GradientDrawable ebg = new GradientDrawable();
            ebg.setColor(Color.parseColor(noEc ? "#2B2410" : "#181528"));
            ebg.setCornerRadius(dp(16));
            ebg.setStroke(dp(noEc ? 2 : 1), Color.parseColor(noEc ? "#FFE258" : "#8098B8"));
            mEcOptionBtn.setBackground(ebg);
        }
        boolean battleOn = PikaNative.nativeIsBattleActive();
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), battleOn);
        if (mHomeBattleBtn != null) {
            mHomeBattleBtn.setText(PikaI18n.btnBattleToggle(lang, battleOn, true));
            GradientDrawable hbg = new GradientDrawable();
            hbg.setColor(Color.parseColor(battleOn ? "#4A1624" : "#3B150E"));
            hbg.setCornerRadius(dp(16));
            hbg.setStroke(dp(battleOn ? 2 : 1), Color.parseColor(battleOn ? "#FF8FA8" : "#FF7838"));
            mHomeBattleBtn.setBackground(hbg);
        }
        if (mMonoBattleScroll != null) {
            mMonoBattleScroll.setVisibility(battleOn ? View.VISIBLE : View.GONE);
        }
        if (battleOn) {
            String[] spLabels = PikaI18n.getBattleSpeciesLabels(lang);
            String[] mvLabels = PikaI18n.getBattleMoveShortLabels(lang);
            int pSp = Math.max(0, Math.min(4, PikaNative.nativeGetBattleSpecies(0)));
            int eSp = Math.max(0, Math.min(4, PikaNative.nativeGetBattleSpecies(1)));
            if (mMonoPlayerSpecBtn != null) {
                mMonoPlayerSpecBtn.setText("🔄" + PikaI18n.allyPrefix(lang) + spLabels[pSp]);
            }
            if (mMonoEnemySpecBtn != null) {
                mMonoEnemySpecBtn.setText("🔄" + PikaI18n.enemyPrefix(lang) + spLabels[eSp]);
            }
            for (int s = 0; s < 4; s++) {
                if (mMonoMoveBtns[s] != null) {
                    int mid = PikaNative.nativeGetBattleMoveId(s);
                    if (mid >= 0 && mid < mvLabels.length) {
                        mMonoMoveBtns[s].setText(mvLabels[mid]);
                    }
                }
            }
            mHudTitle.setText("⚔️ " + spLabels[pSp] + " VS "
                    + spLabels[eSp] + " · " + PikaVoiceCommander.getVoiceStatusLine());
            return;
        }
        int cur = PikaNative.nativeGetCurrentAnim();
        String[][] cards = PikaI18n.getActionCards(lang);
        if (cur >= 0 && cur < cards.length) {
            mHudTitle.setText(cards[cur][0] + PikaI18n.monoTouchHint(lang));
        }
    }

    private Button makePill(String txt, String strokeHex, String bgHex) {
        Button b = new Button(this);
        b.setAllCaps(false);
        b.setText(txt);
        b.setTextColor(Color.WHITE);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.2f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setPadding(dp(10), dp(2), dp(10), dp(2));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.parseColor(bgHex));
        bg.setCornerRadius(dp(16));
        bg.setStroke(dp(1), Color.parseColor(strokeHex));
        b.setBackground(bg);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    @SuppressWarnings("deprecation")
    private void applyMirrorGlassModeState() {
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetMirrorGlassMode(mMirrorGlassMode);
        }
        try {
            setRequestedOrientation(mMirrorGlassMode
                    ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                    : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
        } catch (Throwable ignored) {
        }
        if (mMirrorToggleBtn != null) {
            mMirrorToggleBtn.setText(PikaI18n.btnMirrorToggle(PikaI18n.getLang(this), mMirrorGlassMode));
        }
        try {
            Window w = getWindow();
            if (w != null && mMirrorGlassMode) {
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
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (PikaGamepad.handleKeyEvent(this, event)) {
            updateHudLabel();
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
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetMirrorGlassMode(mMirrorGlassMode);
            PikaNative.nativeOnSurfaceCreated(MainActivity.this, "");
            PikaNative.uploadModelsAndTextures(MainActivity.this);
        }
    }

    @Override
    public void onSurfaceChanged(GL10 gl, int width, int height) {
        mSurfaceW = Math.max(1, width);
        mSurfaceH = Math.max(1, height);
    }

    @Override
    public void onDrawFrame(GL10 gl) {
        if (!PikaNative.isLoaded()) return;
        PikaNative.pollAndReloadUiTexturesIfNeeded(getApplicationContext());
        PikaNative.nativeRenderMonoFrame(mSurfaceW, mSurfaceH);
        PikaScreenshotHelper.onMonoGlFrameRendered(getApplicationContext(), mSurfaceW, mSurfaceH);
        com.xreal.sparrow.util.XrGameRecorderRelay.onGlFrameRendered(getApplicationContext(), mSurfaceW, mSurfaceH);
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), PikaNative.nativeIsBattleActive());
        int ev = PikaNative.nativePollPendingEvent();
        if (ev != 0) {
            PikaNative.dispatchFeedback(getApplicationContext(), ev);
            mUiHandler.post(this::updateHudLabel);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (mRoot != null && mBuiltLang != PikaI18n.getLang(this)) {
            rebuildOverlays();
        }
        applyMirrorGlassModeState();
        updateHudLabel();
        if (mGlView != null) mGlView.onResume();
    }

    @Override
    protected void onPause() {
        if (mGlView != null) mGlView.onPause();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetMirrorGlassMode(false);
        }
        if (mDisplayManager != null) {
            mDisplayManager.unregisterDisplayListener(mDisplayListener);
        }
        super.onDestroy();
    }
}
