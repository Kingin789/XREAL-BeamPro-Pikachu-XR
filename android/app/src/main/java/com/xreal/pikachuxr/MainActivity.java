package com.xreal.pikachuxr;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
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

    private GLSurfaceView mGlView;
    private DisplayManager mDisplayManager;
    private final Handler mUiHandler = new Handler(Looper.getMainLooper());
    private TextView mHudTitle;
    private LinearLayout mMonoBattleRow;
    private int mSurfaceW = 1080;
    private int mSurfaceH = 1920;
    private float mLastX = 0f, mLastY = 0f, mPinchSpan = 0f;
    private boolean mForcePhone3D = false;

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
        PikaNative.injectHexagonDspEnv(this);
        PikaNative.ensureLoaded(this);
        PikaNative.prewarmAudioAsync(this);

        super.onCreate(savedInstanceState);

        Intent launchIntent = getIntent();
        String serviceParams = PikaNative.extractServiceParamsFromIntent(launchIntent);
        mForcePhone3D = (launchIntent != null) && launchIntent.getBooleanExtra("force_phone_3d", false);
        boolean forceMr = (launchIntent != null) && launchIntent.getBooleanExtra("force_mr_mode", false);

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

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);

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

        root.addView(mGlView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Top Overlay Bar (Switch to XREAL Glasses MR + Form Switcher)
        LinearLayout topOverlay = new LinearLayout(this);
        topOverlay.setOrientation(LinearLayout.VERTICAL);
        topOverlay.setPadding(dp(12), dp(22), dp(12), dp(8));

        LinearLayout row1 = new LinearLayout(this);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        Button mrBtn = makePill("🖐 切入XREAL裸手3D空间MR", "#FFE047", "#3A2808");
        mrBtn.setOnClickListener(v -> {
            Intent mr = new Intent();
            mr.putExtra("force_mr_mode", true);
            PikaEntryActivity.dispatchNativeMrDualDisplay(MainActivity.this, mr, PikaNative.getServiceParamsCached());
            finish();
        });
        row1.addView(mrBtn);

        String[] forms = {"⚡雄性", "💛爱心尾", "✨闪光", "🐉非人形兽"};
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
        topOverlay.addView(row1);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams r2Lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        r2Lp.topMargin = dp(6);
        row2.setLayoutParams(r2Lp);

        final LinearLayout playDrawer = new LinearLayout(this);
        playDrawer.setOrientation(LinearLayout.HORIZONTAL);
        playDrawer.setVisibility(View.GONE);

        final Button triBtn = makePill("▼ 玩法", "#FFE066", "#2B2210");
        triBtn.setOnClickListener(v -> {
            boolean openNow = (playDrawer.getVisibility() != View.VISIBLE);
            playDrawer.setVisibility(openNow ? View.VISIBLE : View.GONE);
            triBtn.setText(openNow ? "▲ 收起" : "▼ 玩法");
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });
        row2.addView(triBtn);

        Button feedBtn = makePill("🍓 喂食物", "#FF85A8", "#2E1524");
        LinearLayout.LayoutParams fdLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        fdLp.leftMargin = dp(8);
        feedBtn.setLayoutParams(fdLp);
        feedBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(5);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText("▼ 玩法");
            PikaNative.dispatchFeedback(getApplicationContext(), (5 << 8) | 10);
            updateHudLabel();
        });
        playDrawer.addView(feedBtn);

        Button battleBtn = makePill("⚔️ 宝可梦对战", "#FF7838", "#301510");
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
            triBtn.setText("▼ 玩法");
            updateHudLabel();
        });
        playDrawer.addView(battleBtn);

        Button fetchBtn = makePill("🎾 丢球捡回", "#FFE047", "#36280A");
        LinearLayout.LayoutParams fbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        fbLp.leftMargin = dp(8);
        fetchBtn.setLayoutParams(fbLp);
        fetchBtn.setOnClickListener(v -> {
            PikaNative.nativeTriggerUiAction(203);
            playDrawer.setVisibility(View.GONE);
            triBtn.setText("▼ 玩法");
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 8);
            updateHudLabel();
        });
        playDrawer.addView(fetchBtn);
        row2.addView(playDrawer);
        topOverlay.addView(row2);

        mMonoBattleRow = new LinearLayout(this);
        mMonoBattleRow.setOrientation(LinearLayout.HORIZONTAL);
        mMonoBattleRow.setVisibility(View.GONE);
        LinearLayout.LayoutParams mbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
        mbLp.topMargin = dp(6);
        mMonoBattleRow.setLayoutParams(mbLp);
        String[] mvNames = {"⚡十万伏特", "💨电光一闪", "🗡️铁尾", "🌐电球", "🏳️退出"};
        String[] mvStroke = {"#FFE042", "#7AEFFF", "#DCE6F8", "#FFB838", "#FF8FA8"};
        for (int mi = 0; mi < mvNames.length; mi++) {
            final int mIdx = mi;
            Button mb = makePill(mvNames[mi], mvStroke[mi], "#241628");
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(34));
            if (mi > 0) lp.leftMargin = dp(5);
            mb.setLayoutParams(lp);
            mb.setOnClickListener(v -> {
                if (mIdx < 4) PikaNative.nativeUseBattleMove(mIdx);
                else PikaNative.nativeTriggerUiAction(211);
                updateHudLabel();
            });
            mMonoBattleRow.addView(mb);
        }
        topOverlay.addView(mMonoBattleRow);

        mHudTitle = new TextView(this);
        mHudTitle.setTextColor(Color.parseColor("#FFF0A6"));
        mHudTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
        mHudTitle.setTypeface(Typeface.DEFAULT_BOLD);
        mHudTitle.setPadding(dp(4), dp(6), dp(4), 0);
        topOverlay.addView(mHudTitle);

        root.addView(topOverlay, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));

        // Bottom 24-Action Horizontal Ribbon + Prev/Next/Auto Controls
        LinearLayout botPanel = new LinearLayout(this);
        botPanel.setOrientation(LinearLayout.VERTICAL);
        botPanel.setPadding(dp(10), dp(6), dp(10), dp(16));

        HorizontalScrollView hsv = new HorizontalScrollView(this);
        hsv.setHorizontalScrollBarEnabled(false);
        LinearLayout ribbon = new LinearLayout(this);
        ribbon.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < 24; i++) {
            final int aidx = i;
            Button ab = makePill(PikaNative.SHORT_ACTION_LABELS[i], "#FFD858", "#1E162C");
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

        root.addView(botPanel, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));

        setContentView(root);
        updateHudLabel();

        mDisplayManager = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (mDisplayManager != null) {
            mDisplayManager.registerDisplayListener(mDisplayListener, mUiHandler);
        }
    }

    private void updateHudLabel() {
        if (mHudTitle == null || !PikaNative.isLoaded()) return;
        boolean battleOn = PikaNative.nativeIsBattleActive();
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), battleOn);
        if (mMonoBattleRow != null) {
            mMonoBattleRow.setVisibility(battleOn ? View.VISIBLE : View.GONE);
        }
        if (battleOn) {
            mHudTitle.setText("⚔️ 皮卡丘 VS 喷火龙 · " + PikaVoiceCommander.getVoiceStatusLine());
            return;
        }
        int cur = PikaNative.nativeGetCurrentAnim();
        if (cur >= 0 && cur < PikaNative.ACTION_CARDS.length) {
            mHudTitle.setText(PikaNative.ACTION_CARDS[cur][0] + "  （单指旋转/抚摸 · 双指缩放）");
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

    @Override
    public void onSurfaceCreated(GL10 gl, EGLConfig config) {
        if (PikaNative.isLoaded()) {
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
        PikaNative.nativeRenderMonoFrame(mSurfaceW, mSurfaceH);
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
        if (mGlView != null) mGlView.onResume();
    }

    @Override
    protected void onPause() {
        if (mGlView != null) mGlView.onPause();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (mDisplayManager != null) {
            mDisplayManager.unregisterDisplayListener(mDisplayListener);
        }
        super.onDestroy();
    }
}
