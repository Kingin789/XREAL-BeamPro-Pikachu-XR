package com.xreal.pikachuxr;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.ActivityOptions;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.display.DisplayManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.GridLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.xreal.sparrow.util.ServerNameHelper;

import java.util.Map;

/**
 * Companion 24-Action One-By-One Test Deck & 3D Blind-Touch Controller on Display 0 (Phone Screen).
 * Coexists 100% cleanly alongside com.xreal.starhandxr & com.xreal.solarorb.
 */
public class PikaMrControlActivity extends Activity implements SensorEventListener, DisplayManager.DisplayListener {
    private static final String TAG = "PikachuXR";
    private static final String ACTION_USB_PERMISSION = "com.xreal.pikachuxr.USB_PERMISSION";
    private static final int XREAL_USB_VENDOR_ID = 0x3318;
    private static final int REQ_CAMERA_PERM = 1001;

    private static volatile PikaMrControlActivity sControlInstance;

    private DisplayManager mDisplayManager;
    private SensorManager mSensorManager;
    private Sensor mRotSensor;
    private TextView mStatusView;
    private TextView mVoiceStatusView;
    private LinearLayout mBattlePanel;
    private final Button[] mActionButtons = new Button[24];
    private final Button[] mFormButtons = new Button[4];
    private Button mAutoCycleBtn;
    private Button mSpatialModeBtn;
    private final Handler mHandler = new Handler(Looper.getMainLooper());
    private int mLastLaunchedDisplayId = -1;
    private boolean mResumed = false;
    private boolean mReceiversRegistered = false;
    private boolean mUsbPromptInFlight = false;
    private int mHandVisMode = 0;
    private int mLastHighlightedAnim = -1;
    private int mLastHighlightedForm = -1;
    private boolean mLastAutoCycle = false;
    private int mLastSpatialModeState = -1;

    private float mLastTouchX = 0f;
    private float mLastTouchY = 0f;
    private float mPinchStartSpan = 0f;
    private long mLastTapMs = 0L;

    private final BroadcastReceiver mUsbReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) return;
            String action = intent.getAction();
            if (ACTION_USB_PERMISSION.equals(action)) {
                mUsbPromptInFlight = false;
                boolean granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);
                Log.i(TAG, "XREAL USB 0x3318 permission result: granted=" + granted);
                ensureXrealUsbPermissionsAndRetry();
            } else if (UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(action)) {
                mHandler.postDelayed(() -> ensureXrealUsbPermissionsAndRetry(), 350L);
            }
        }
    };

    public static void ensureVisibleOnPhoneDisplay(Context ctx, int alreadyLaunchedExtDisplayId) {
        if (ctx == null) return;
        PikaMrControlActivity inst = sControlInstance;
        if (inst != null && !inst.isFinishing()) {
            if (alreadyLaunchedExtDisplayId > 0) {
                inst.mLastLaunchedDisplayId = alreadyLaunchedExtDisplayId;
            }
            int dispId = Display.DEFAULT_DISPLAY;
            if (Build.VERSION.SDK_INT >= 30 && inst.getDisplay() != null) {
                dispId = inst.getDisplay().getDisplayId();
            }
            if (dispId == Display.DEFAULT_DISPLAY && inst.mResumed) {
                try {
                    ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
                    if (am != null) {
                        am.moveTaskToFront(inst.getTaskId(), ActivityManager.MOVE_TASK_NO_USER_ACTION);
                    }
                } catch (Throwable ignored) {
                }
                return;
            }
        }

        try {
            Context appCtx = ctx.getApplicationContext();
            Intent ci = new Intent(appCtx, PikaMrControlActivity.class);
            ci.putExtra("common_service_params", PikaNative.getServiceParamsCached());
            if (alreadyLaunchedExtDisplayId > 0) {
                ci.putExtra("glass_already_launched_display", alreadyLaunchedExtDisplayId);
            }
            ci.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
            if (Build.VERSION.SDK_INT >= 26) {
                ActivityOptions opts = ActivityOptions.makeBasic();
                opts.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
                appCtx.startActivity(ci, opts.toBundle());
            } else {
                appCtx.startActivity(ci);
            }
        } catch (Throwable t) {
            Log.w(TAG, "ensureVisibleOnPhoneDisplay notice: " + t.getMessage());
        }
    }

    public static void finishControllerInstance() {
        PikaMrControlActivity inst = sControlInstance;
        if (inst != null) {
            try {
                inst.runOnUiThread(() -> {
                    try {
                        inst.finish();
                    } catch (Throwable ignored) {
                    }
                });
            } catch (Throwable ignored) {
            }
        }
    }

    private void syncHighlightState() {
        if (!PikaNative.isLoaded()) return;
        int curAnim = PikaNative.nativeGetCurrentAnim();
        int curForm = PikaNative.nativeGetCurrentForm();
        boolean autoCyc = PikaNative.nativeIsAutoCycle();

        if (curAnim != mLastHighlightedAnim) {
            mLastHighlightedAnim = curAnim;
            for (int i = 0; i < 24; i++) {
                Button b = mActionButtons[i];
                if (b == null) continue;
                boolean active = (i == curAnim);
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(Color.parseColor(active ? "#4B3506" : "#1D1628"));
                bg.setCornerRadius(dp(8));
                bg.setStroke(dp(active ? 2 : 1), Color.parseColor(active ? "#FFE44D" : "#5E5278"));
                b.setBackground(bg);
                b.setTextColor(active ? Color.parseColor("#FFF8B8") : Color.WHITE);
            }
        }

        if (curForm != mLastHighlightedForm) {
            mLastHighlightedForm = curForm;
            String[] strokes = {"#FFE042", "#FF78B4", "#FFB028", "#48E8FF"};
            for (int f = 0; f < 4; f++) {
                Button fb = mFormButtons[f];
                if (fb == null) continue;
                boolean active = (f == curForm);
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(Color.parseColor(active ? "#3D2B10" : "#181324"));
                bg.setCornerRadius(dp(9));
                bg.setStroke(dp(active ? 2 : 1), Color.parseColor(strokes[f]));
                fb.setBackground(bg);
            }
        }

        if (mAutoCycleBtn != null && autoCyc != mLastAutoCycle) {
            mLastAutoCycle = autoCyc;
            mAutoCycleBtn.setText(autoCyc ? "⏸ 轮播中(点停)" : "🔄 自动轮播24");
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(Color.parseColor(autoCyc ? "#16422C" : "#1D1628"));
            bg.setCornerRadius(dp(9));
            bg.setStroke(dp(autoCyc ? 2 : 1), Color.parseColor(autoCyc ? "#4EF89E" : "#FFD648"));
            mAutoCycleBtn.setBackground(bg);
        }

        int spMode = PikaNative.nativeIsSpatialPetMode() ? 1 : 0;
        if (mSpatialModeBtn != null && spMode != mLastSpatialModeState) {
            mLastSpatialModeState = spMode;
            boolean isSp = (spMode == 1);
            mSpatialModeBtn.setText(isSp ? "🏠 空间宠物中" : "🎯 眼前测试台");
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(Color.parseColor(isSp ? "#123D2B" : "#261B3B"));
            bg.setCornerRadius(dp(9));
            bg.setStroke(dp(2), Color.parseColor(isSp ? "#4EF8A0" : "#8CC8FF"));
            mSpatialModeBtn.setBackground(bg);
        }

        boolean battleOn = PikaNative.nativeIsBattleActive();
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), battleOn);
        if (mBattlePanel != null) {
            int wantVis = battleOn ? android.view.View.VISIBLE : android.view.View.GONE;
            if (mBattlePanel.getVisibility() != wantVis) {
                mBattlePanel.setVisibility(wantVis);
            }
        }
        if (battleOn && mVoiceStatusView != null) {
            mVoiceStatusView.setText(PikaVoiceCommander.getVoiceStatusLine());
        }
    }

    private final Runnable mStatusUpdater = new Runnable() {
        @Override
        public void run() {
            if (PikaNative.isLoaded()) {
                if (mStatusView != null) {
                    mStatusView.setText(PikaNative.nativeGetStatusText());
                }
                syncHighlightState();
            }
            mHandler.postDelayed(this, 180L);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        PikaNative.injectHexagonDspEnv(this);
        PikaNative.ensureLoaded(this);

        super.onCreate(savedInstanceState);

        if (Build.VERSION.SDK_INT >= 30 && getDisplay() != null && getDisplay().getDisplayId() != Display.DEFAULT_DISPLAY) {
            try {
                Context appCtxBounce = getApplicationContext();
                Intent ci = new Intent(appCtxBounce, PikaMrControlActivity.class);
                if (getIntent() != null && getIntent().getExtras() != null) {
                    ci.putExtras(getIntent().getExtras());
                }
                ci.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ActivityOptions opts = ActivityOptions.makeBasic();
                opts.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
                appCtxBounce.startActivity(ci, opts.toBundle());
            } catch (Throwable ignored) {
            }
            finish();
            overridePendingTransition(0, 0);
            return;
        }

        sControlInstance = this;
        setVolumeControlStream(android.media.AudioManager.STREAM_MUSIC);
        requestWindowFeature(Window.FEATURE_NO_TITLE);

        Window w = getWindow();
        if (w != null) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                    | WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED);
            w.setStatusBarColor(Color.parseColor("#110D1A"));
            w.setNavigationBarColor(Color.parseColor("#110D1A"));
        }

        Intent intent = getIntent();
        if (intent != null) {
            int preLaunched = intent.getIntExtra("glass_already_launched_display", -1);
            if (preLaunched > 0) {
                mLastLaunchedDisplayId = preLaunched;
            }
            String params = PikaNative.extractServiceParamsFromIntent(intent);
            if (!params.isEmpty()) {
                PikaNative.setServiceParamsCached(params);
            }
        }

        registerUsbReceivers();

        mDisplayManager = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        if (mDisplayManager != null) {
            mDisplayManager.registerDisplayListener(this, mHandler);
        }

        mSensorManager = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        if (mSensorManager != null) {
            mRotSensor = mSensorManager.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);
            if (mRotSensor == null) {
                mRotSensor = mSensorManager.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
            }
        }

        buildCompanionUi();
        requestCameraAndUsbPermissions();
        ensureGlassActivityOnExternalDisplay(false);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (intent != null) {
            int preLaunched = intent.getIntExtra("glass_already_launched_display", -1);
            if (preLaunched > 0) {
                mLastLaunchedDisplayId = preLaunched;
            }
            String params = PikaNative.extractServiceParamsFromIntent(intent);
            if (!params.isEmpty()) {
                PikaNative.setServiceParamsCached(params);
            }
        }
        ensureGlassActivityOnExternalDisplay(false);
        syncHighlightState();
    }

    private void registerUsbReceivers() {
        if (mReceiversRegistered) return;
        try {
            IntentFilter filter = new IntentFilter();
            filter.addAction(ACTION_USB_PERMISSION);
            filter.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);
            if (Build.VERSION.SDK_INT >= 33) {
                registerReceiver(mUsbReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
            } else {
                registerReceiver(mUsbReceiver, filter);
            }
            mReceiversRegistered = true;
        } catch (Throwable ignored) {
        }
    }

    private void requestCameraAndUsbPermissions() {
        try {
            if (Build.VERSION.SDK_INT >= 23) {
                boolean needCam = checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED;
                boolean needMic = checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED;
                if (needCam || needMic) {
                    requestPermissions(new String[]{
                            Manifest.permission.CAMERA,
                            Manifest.permission.RECORD_AUDIO
                    }, REQ_CAMERA_PERM);
                    return;
                }
            }
        } catch (Throwable ignored) {
        }
        onCameraReadyCheckUsbOrRetry();
    }

    private void onCameraReadyCheckUsbOrRetry() {
        String nrServerPkg = ServerNameHelper.resolveInstalledNrServerPackage(this);
        if (nrServerPkg == null || nrServerPkg.isEmpty()) {
            ensureXrealUsbPermissionsAndRetry();
        } else {
            PikaGlassActivity.retryInitIfActive();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_CAMERA_PERM) {
            onCameraReadyCheckUsbOrRetry();
        }
    }

    private void ensureXrealUsbPermissionsAndRetry() {
        String nrServerPkg = ServerNameHelper.resolveInstalledNrServerPackage(this);
        if (nrServerPkg != null && !nrServerPkg.isEmpty()) {
            PikaGlassActivity.retryInitIfActive();
            return;
        }
        try {
            UsbManager usbMgr = (UsbManager) getSystemService(Context.USB_SERVICE);
            if (usbMgr == null) return;
            Map<String, UsbDevice> devList = usbMgr.getDeviceList();
            if (devList == null || devList.isEmpty()) return;

            boolean allGranted = true;
            for (UsbDevice dev : devList.values()) {
                if (dev != null && dev.getVendorId() == XREAL_USB_VENDOR_ID) {
                    if (!usbMgr.hasPermission(dev)) {
                        allGranted = false;
                        if (!mUsbPromptInFlight) {
                            mUsbPromptInFlight = true;
                            int flags = (Build.VERSION.SDK_INT >= 31) ? PendingIntent.FLAG_MUTABLE : 0;
                            Intent piIntent = new Intent(ACTION_USB_PERMISSION);
                            piIntent.setPackage(getPackageName());
                            PendingIntent pi = PendingIntent.getBroadcast(this, 0, piIntent, flags);
                            usbMgr.requestPermission(dev, pi);
                        }
                        break;
                    }
                }
            }
            if (allGranted) {
                PikaGlassActivity.retryInitIfActive();
            }
        } catch (Throwable t) {
            Log.w(TAG, "ensureXrealUsbPermissionsAndRetry notice: " + t.getMessage());
        }
    }

    private void buildCompanionUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#110D1A"));
        int pad = dp(10);
        root.setPadding(pad, dp(14), pad, dp(8));

        // 1. Header
        TextView title = new TextView(this);
        title.setText("⚡ 皮卡丘 AR 空间伙伴 XR · 24动作逐一测试台");
        title.setTextColor(Color.parseColor("#FFE24A"));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16.5f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        // 2. Top System Row
        LinearLayout sysRow = new LinearLayout(this);
        sysRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams srLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        srLp.topMargin = dp(4);
        sysRow.setLayoutParams(srLp);

        Button btnRebind = createStyledButton("重连眼镜3D", "#46F098", 11.5f);
        LinearLayout.LayoutParams s1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.95f);
        s1Lp.rightMargin = dp(4);
        btnRebind.setLayoutParams(s1Lp);
        btnRebind.setOnClickListener(v -> {
            mLastLaunchedDisplayId = -1;
            ensureGlassActivityOnExternalDisplay(true);
            PikaGlassActivity.retryInitIfActive();
        });
        sysRow.addView(btnRebind);

        Button btnPhone3D = createStyledButton("手机3D同源台", "#88C8FF", 11.5f);
        LinearLayout.LayoutParams s2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
        s2Lp.rightMargin = dp(4);
        btnPhone3D.setLayoutParams(s2Lp);
        btnPhone3D.setOnClickListener(v -> {
            Intent mi = new Intent(this, MainActivity.class);
            mi.putExtra("force_phone_3d", true);
            startActivity(mi);
        });
        sysRow.addView(btnPhone3D);

        Button btnUiToggle = createStyledButton("▼ 眼镜UI", "#FFE066", 11.5f);
        LinearLayout.LayoutParams s3Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.85f);
        s3Lp.rightMargin = dp(4);
        btnUiToggle.setLayoutParams(s3Lp);
        btnUiToggle.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(100); // Toggle spatial UI
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });
        sysRow.addView(btnUiToggle);

        Button btnExit = createStyledButton("🚪 退出AR", "#FF5874", 11.5f);
        LinearLayout.LayoutParams s4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.95f);
        btnExit.setLayoutParams(s4Lp);
        btnExit.setOnClickListener(v -> PikaGlassActivity.finishGlassSessionAndReturnToAr(PikaMrControlActivity.this));
        sysRow.addView(btnExit);
        root.addView(sysRow);

        // 3. 4 Character & Non-Humanoid Rig Switcher Row
        LinearLayout formRow = new LinearLayout(this);
        formRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams frLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        frLp.topMargin = dp(4);
        formRow.setLayoutParams(frLp);

        String[] formLabels = {"⚡雄性闪电尾", "💛雌性爱心尾", "✨闪光皮卡丘", "🐉非人形绑骨兽"};
        String[] formCols   = {"#FFE042", "#FF78B4", "#FFB028", "#48E8FF"};
        for (int f = 0; f < 4; f++) {
            final int fid = f;
            Button fb = createStyledButton(formLabels[f], formCols[f], 11.0f);
            mFormButtons[f] = fb;
            LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
            if (f < 3) flp.rightMargin = dp(4);
            fb.setLayoutParams(flp);
            fb.setOnClickListener(v -> {
                if (!PikaNative.isLoaded()) return;
                ensureGlassActivityOnExternalDisplay(false);
                PikaNative.nativeSetCharacterForm(fid);
                mLastHighlightedForm = -1;
                syncHighlightState();
                PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | fid);
            });
            formRow.addView(fb);
        }
        root.addView(formRow);

        // 4. Quick Stepper, Auto-Cycle, Re-Anchor & Hand Mode Row
        LinearLayout stepRow = new LinearLayout(this);
        stepRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams stpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(37));
        stpLp.topMargin = dp(4);
        stepRow.setLayoutParams(stpLp);

        Button btnPrev = createStyledButton("◀ 上一动作", "#FFD648", 11.5f);
        LinearLayout.LayoutParams p1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.9f);
        p1Lp.rightMargin = dp(4);
        btnPrev.setLayoutParams(p1Lp);
        btnPrev.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeStepAnim(-1);
            int cur = PikaNative.nativeGetCurrentAnim();
            syncHighlightState();
            int sfxType = (cur == 5 || cur == 9) ? 6 : (cur == 10 ? 5 : (cur == 3 ? 2 : 1));
            PikaNative.dispatchFeedback(getApplicationContext(), (sfxType << 8) | cur);
        });
        stepRow.addView(btnPrev);

        mAutoCycleBtn = createStyledButton("🔄 自动轮播24", "#FFD648", 11.2f);
        LinearLayout.LayoutParams p2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.15f);
        p2Lp.rightMargin = dp(4);
        mAutoCycleBtn.setLayoutParams(p2Lp);
        mAutoCycleBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeToggleAutoCycle();
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 2);
        });
        stepRow.addView(mAutoCycleBtn);

        Button btnNext = createStyledButton("下一动作 ▶", "#FFD648", 11.5f);
        LinearLayout.LayoutParams p3Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.9f);
        p3Lp.rightMargin = dp(4);
        btnNext.setLayoutParams(p3Lp);
        btnNext.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeStepAnim(1);
            int cur = PikaNative.nativeGetCurrentAnim();
            syncHighlightState();
            int sfxType = (cur == 5 || cur == 9) ? 6 : (cur == 10 ? 5 : (cur == 3 ? 2 : 1));
            PikaNative.dispatchFeedback(getApplicationContext(), (sfxType << 8) | cur);
        });
        stepRow.addView(btnNext);

        final Button btnHand = createStyledButton("🖐 美手", "#9AE6FF", 11.0f);
        LinearLayout.LayoutParams p4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.72f);
        btnHand.setLayoutParams(p4Lp);
        btnHand.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            mHandVisMode = (mHandVisMode + 1) % 3;
            PikaNative.nativeSetHandVisMode(mHandVisMode);
            btnHand.setText(mHandVisMode == 0 ? "🖐 美手" : (mHandVisMode == 1 ? "✨ 星珠" : "👀 裸手"));
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 3);
        });
        stepRow.addView(btnHand);
        root.addView(stepRow);

        // 4B. Room-Scale Environment Pet Bar (Floor Drop / Palm-Perch / Furniture Jump / Build Surfaces)
        LinearLayout envRow = new LinearLayout(this);
        envRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams envLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        envLp.topMargin = dp(4);
        envRow.setLayoutParams(envLp);

        mSpatialModeBtn = createStyledButton("🏠 空间宠物中", "#4EF8A0", 10.8f);
        LinearLayout.LayoutParams e1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.08f);
        e1Lp.rightMargin = dp(4);
        mSpatialModeBtn.setLayoutParams(e1Lp);
        mSpatialModeBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(3); // Toggle Spatial Pet <-> Eye Studio
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 1);
        });
        envRow.addView(mSpatialModeBtn);

        Button btnPalm = createStyledButton("🤲 唤上掌心", "#FFE066", 10.8f);
        LinearLayout.LayoutParams e2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        e2Lp.rightMargin = dp(4);
        btnPalm.setLayoutParams(e2Lp);
        btnPalm.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(6); // Jump onto Hand / Hop off Hand
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 106);
        });
        envRow.addView(btnPalm);

        Button btnJump = createStyledButton("🦘 跳换桌椅", "#74F0FF", 10.8f);
        LinearLayout.LayoutParams e3Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        e3Lp.rightMargin = dp(4);
        btnJump.setLayoutParams(e3Lp);
        btnJump.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(204); // Jump to next table/chair/bed/floor
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 107);
        });
        envRow.addView(btnJump);

        Button btnFurn = createStyledButton("🛋️ 建桌椅台", "#FF9AD5", 10.6f);
        LinearLayout.LayoutParams e4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        btnFurn.setLayoutParams(e4Lp);
        btnFurn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(201); // Spawn Chair + Desk + Bed & Calibrate Floor
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 4);
        });
        envRow.addView(btnFurn);
        root.addView(envRow);

        // 4C. Fixed Small Triangle Expandable Play Menu (🍓 喂食物 · ⚔️ 宝可梦对战 · 🎾 丢球捡回)
        LinearLayout playHeaderRow = new LinearLayout(this);
        playHeaderRow.setOrientation(LinearLayout.HORIZONTAL);
        playHeaderRow.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout.LayoutParams phLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(32));
        phLp.topMargin = dp(4);
        playHeaderRow.setLayoutParams(phLp);

        final String collapsedLabel = "▼ 互动玩法（喂食 / 宝可梦对战 / 丢球）";
        final String expandedLabel  = "▲ 收起玩法（喂食 / 宝可梦对战 / 丢球）";
        final Button btnPlayToggle = createStyledButton(collapsedLabel, "#FFE066", 10.8f);
        btnPlayToggle.setPadding(dp(14), dp(2), dp(14), dp(2));
        btnPlayToggle.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));
        playHeaderRow.addView(btnPlayToggle);
        root.addView(playHeaderRow);

        final LinearLayout playRow = new LinearLayout(this);
        playRow.setOrientation(LinearLayout.HORIZONTAL);
        playRow.setVisibility(android.view.View.GONE);
        LinearLayout.LayoutParams plLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(38));
        plLp.topMargin = dp(4);
        playRow.setLayoutParams(plLp);

        btnPlayToggle.setOnClickListener(v -> {
            boolean openNow = (playRow.getVisibility() != android.view.View.VISIBLE);
            playRow.setVisibility(openNow ? android.view.View.VISIBLE : android.view.View.GONE);
            btnPlayToggle.setText(openNow ? expandedLabel : collapsedLabel);
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });

        Button btnFeed = createStyledButton("🍓 喂食物", "#FF85A8", 11.0f);
        LinearLayout.LayoutParams fdLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.9f);
        fdLp.rightMargin = dp(4);
        btnFeed.setLayoutParams(fdLp);
        btnFeed.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(5);
            playRow.setVisibility(android.view.View.GONE);
            btnPlayToggle.setText(collapsedLabel);
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 5);
        });
        playRow.addView(btnFeed);

        Button btnBattle = createStyledButton("⚔️ 宝可梦对战", "#FF7838", 11.2f);
        LinearLayout.LayoutParams btLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.15f);
        btLp.rightMargin = dp(4);
        btnBattle.setLayoutParams(btLp);
        btnBattle.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            if (Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_CAMERA_PERM);
            }
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(210);
            playRow.setVisibility(android.view.View.GONE);
            btnPlayToggle.setText(collapsedLabel);
            syncHighlightState();
        });
        playRow.addView(btnBattle);

        Button btnFetch = createStyledButton("🎾 丢球捡回", "#FFE047", 11.0f);
        LinearLayout.LayoutParams ftLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.95f);
        btnFetch.setLayoutParams(ftLp);
        btnFetch.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(203);
            playRow.setVisibility(android.view.View.GONE);
            btnPlayToggle.setText(collapsedLabel);
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 8);
        });
        playRow.addView(btnFetch);
        root.addView(playRow);

        // 4D. Dynamic Pokémon Turn-Based Battle Deck + Live Voice Command Monitor (Auto-shows in Battle!)
        mBattlePanel = new LinearLayout(this);
        mBattlePanel.setOrientation(LinearLayout.VERTICAL);
        mBattlePanel.setVisibility(android.view.View.GONE);
        mBattlePanel.setPadding(dp(7), dp(6), dp(7), dp(6));
        LinearLayout.LayoutParams bpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bpLp.topMargin = dp(4);
        mBattlePanel.setLayoutParams(bpLp);
        GradientDrawable battleBg = new GradientDrawable();
        battleBg.setColor(Color.parseColor("#28131A"));
        battleBg.setCornerRadius(dp(10));
        battleBg.setStroke(dp(2), Color.parseColor("#FF7E38"));
        mBattlePanel.setBackground(battleBg);

        mVoiceStatusView = new TextView(this);
        mVoiceStatusView.setText("🎙️ 语音监听中：请喊「皮卡丘，使用十万伏特 / 电光一闪 / 铁尾 / 电球！」");
        mVoiceStatusView.setTextColor(Color.parseColor("#FFE892"));
        mVoiceStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.8f);
        mVoiceStatusView.setTypeface(Typeface.DEFAULT_BOLD);
        mBattlePanel.addView(mVoiceStatusView);

        LinearLayout moveRow = new LinearLayout(this);
        moveRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams mrLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        mrLp.topMargin = dp(4);
        moveRow.setLayoutParams(mrLp);

        String[] mvLabels = {"⚡十万伏特", "💨电光一闪", "🗡️铁尾", "🌐电球", "🔄再战", "🏳️退出"};
        String[] mvCols   = {"#FFE042",   "#7AEFFF",   "#DCE6F8", "#FFB838", "#4EF89E", "#FF8FA8"};
        for (int mi = 0; mi < mvLabels.length; mi++) {
            final int mIdx = mi;
            Button mb = createStyledButton(mvLabels[mi], mvCols[mi], 9.8f);
            mb.setPadding(dp(2), dp(1), dp(2), dp(1));
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.MATCH_PARENT, (mi < 4) ? 1.15f : 0.78f);
            if (mi < mvLabels.length - 1) mlp.rightMargin = dp(3);
            mb.setLayoutParams(mlp);
            mb.setOnClickListener(v -> {
                if (!PikaNative.isLoaded()) return;
                if (mIdx < 4) PikaNative.nativeUseBattleMove(mIdx);
                else if (mIdx == 4) PikaNative.nativeTriggerUiAction(212);
                else PikaNative.nativeTriggerUiAction(211);
                syncHighlightState();
            });
            moveRow.addView(mb);
        }
        mBattlePanel.addView(moveRow);
        root.addView(mBattlePanel);

        // 5. Scrollable 24-Action One-Tap Matrix (6 rows x 4 cols) + Expression Override Row
        ScrollView scroll = new ScrollView(this);
        LinearLayout.LayoutParams scLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.35f);
        scLp.topMargin = dp(5);
        scroll.setLayoutParams(scLp);

        LinearLayout scrollInner = new LinearLayout(this);
        scrollInner.setOrientation(LinearLayout.VERTICAL);

        GridLayout grid = new GridLayout(this);
        grid.setColumnCount(4);
        for (int i = 0; i < 24; i++) {
            final int animIdx = i;
            Button ab = createStyledButton(PikaNative.SHORT_ACTION_LABELS[i], "#5E5278", 10.6f);
            ab.setPadding(dp(2), dp(1), dp(2), dp(1));
            mActionButtons[i] = ab;
            GridLayout.LayoutParams glp = new GridLayout.LayoutParams();
            glp.width = 0;
            glp.height = dp(36);
            glp.columnSpec = GridLayout.spec(GridLayout.UNDEFINED, 1f);
            glp.setMargins(dp(2), dp(2), dp(2), dp(2));
            ab.setLayoutParams(glp);
            ab.setOnClickListener(v -> {
                if (!PikaNative.isLoaded()) return;
                ensureGlassActivityOnExternalDisplay(false);
                PikaNative.nativePlayAnim(animIdx);
                syncHighlightState();
                int sfxType = (animIdx == 5 || animIdx == 9) ? 6 : (animIdx == 10 ? 5 : (animIdx == 3 ? 2 : 1));
                PikaNative.dispatchFeedback(getApplicationContext(), (sfxType << 8) | animIdx);
            });
            grid.addView(ab);
        }
        scrollInner.addView(grid);

        // Facial UV Expression Override Test Row inside Scroll
        LinearLayout exprRow = new LinearLayout(this);
        exprRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams exLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34));
        exLp.topMargin = dp(3);
        exprRow.setLayoutParams(exLp);

        String[] exprLabels = {"🎭自动表情", "😊甜萌默认", "😆弯眼大笑", "😠挑眉放电", "🥺八字委屈", "😵紧闭晕眩"};
        int[] exprVals      = {-1, 0, 1, 2, 3, 4};
        for (int e = 0; e < exprLabels.length; e++) {
            final int ev = exprVals[e];
            final int exprIdx = e + 1;
            Button eb = createStyledButton(exprLabels[e], "#B89CFF", 9.6f);
            eb.setPadding(dp(1), 0, dp(1), 0);
            LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
            if (e < exprLabels.length - 1) elp.rightMargin = dp(3);
            eb.setLayoutParams(elp);
            eb.setOnClickListener(v -> {
                if (!PikaNative.isLoaded()) return;
                PikaNative.nativeSetExpressionOverride(ev);
                int packed = (ev >= 0) ? ((1 << 8) | (110 + ev)) : ((7 << 8) | exprIdx);
                PikaNative.dispatchFeedback(getApplicationContext(), packed);
            });
            exprRow.addView(eb);
        }
        scrollInner.addView(exprRow);
        scroll.addView(scrollInner);
        root.addView(scroll);

        // 6. Live Telemetry Status Box
        mStatusView = new TextView(this);
        mStatusView.setText("正在连接 XREAL 6DoF + 裸手空间角色骨骼引擎...");
        mStatusView.setTextColor(Color.parseColor("#FFE885"));
        mStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.2f);
        mStatusView.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        mStatusView.setPadding(dp(9), dp(5), dp(9), dp(5));
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(4);
        mStatusView.setLayoutParams(stLp);
        GradientDrawable statusBg = new GradientDrawable();
        statusBg.setColor(Color.parseColor("#1D1430"));
        statusBg.setCornerRadius(dp(8));
        statusBg.setStroke(dp(1), Color.parseColor("#FFD24C"));
        mStatusView.setBackground(statusBg);
        root.addView(mStatusView);

        // 7. Bottom Multi-Touch 3D Trackpad (Rotate / Pinch Scale / Double-Tap Re-center)
        FrameLayout trackpad = new FrameLayout(this);
        LinearLayout.LayoutParams tpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 0.68f);
        tpLp.topMargin = dp(5);
        trackpad.setLayoutParams(tpLp);

        GradientDrawable tpBg = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{Color.parseColor("#241934"), Color.parseColor("#100B1A")});
        tpBg.setCornerRadius(dp(14));
        tpBg.setStroke(dp(2), Color.parseColor("#FFE047"));
        trackpad.setBackground(tpBg);

        TextView tpHint = new TextView(this);
        tpHint.setGravity(Gravity.CENTER);
        tpHint.setText("【 🐶 训犬手势：☝️伸指2秒→绕一圈=指挥后空翻 ｜ 🤲胸前伸手心=握手/换手 】\n"
                + "【 ✊握拳稳停=坐下 ｜ 🖐⬇️掌心下压=趴下(再压一次=打滚) ｜ 👋⬅️向内招手=唤回坐好 】\n"
                + "【 顶部固定 ▼ 小三角：展开 🍓喂食物 / ⚔️宝可梦对战(支持语音喊招) / 🎾丢球 】");
        tpHint.setTextColor(Color.parseColor("#F5E6B8"));
        tpHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.0f);
        trackpad.addView(tpHint, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        trackpad.setOnTouchListener((v, ev) -> {
            if (!PikaNative.isLoaded()) return true;
            float w = Math.max(1f, v.getWidth());
            float h = Math.max(1f, v.getHeight());
            int count = ev.getPointerCount();
            int act = ev.getActionMasked();

            if (act == MotionEvent.ACTION_POINTER_DOWN && count >= 2) {
                float dx = ev.getX(0) - ev.getX(1);
                float dy = ev.getY(0) - ev.getY(1);
                mPinchStartSpan = (float) Math.hypot(dx, dy);
                return true;
            }
            if (act == MotionEvent.ACTION_MOVE && count >= 2) {
                float dx = ev.getX(0) - ev.getX(1);
                float dy = ev.getY(0) - ev.getY(1);
                float span = (float) Math.hypot(dx, dy);
                if (mPinchStartSpan > 12f && span > 12f) {
                    float ratio = span / mPinchStartSpan;
                    mPinchStartSpan = span;
                    PikaNative.nativeAdjustScale(ratio);
                }
                return true;
            }
            if (act == MotionEvent.ACTION_POINTER_UP) {
                mPinchStartSpan = 0f;
                if (count - 1 >= 1) {
                    int rem = (ev.getActionIndex() == 0) ? 1 : 0;
                    mLastTouchX = ev.getX(rem);
                    mLastTouchY = ev.getY(rem);
                }
                return true;
            }

            float nx = (ev.getX() / w) * 2.0f - 1.0f;
            float ny = 1.0f - (ev.getY() / h) * 2.0f;
            if (act == MotionEvent.ACTION_DOWN) {
                mLastTouchX = ev.getX();
                mLastTouchY = ev.getY();
                long now = System.currentTimeMillis();
                if (now - mLastTapMs < 300L) {
                    PikaNative.nativeTriggerUiAction(202); // Re-toss PokéBall on floor OR Eye-level re-anchor
                    PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 3);
                }
                mLastTapMs = now;
                PikaNative.nativeOnTouchpad(0, nx, ny, 0f, 0f);
            } else if (act == MotionEvent.ACTION_MOVE) {
                float dx = (ev.getX() - mLastTouchX) / w;
                float dy = (ev.getY() - mLastTouchY) / h;
                mLastTouchX = ev.getX();
                mLastTouchY = ev.getY();
                PikaNative.nativeOnTouchpad(2, nx, ny, dx, dy);
            } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                mPinchStartSpan = 0f;
                PikaNative.nativeOnTouchpad(1, nx, ny, 0f, 0f);
            }
            return true;
        });
        root.addView(trackpad);
        setContentView(root);
        syncHighlightState();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        PikaGlassActivity.finishGlassSessionAndReturnToAr(this);
    }

    private Button createStyledButton(String text, String strokeHex, float spSize) {
        Button b = new Button(this);
        b.setAllCaps(false);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, spSize);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setPadding(dp(4), dp(2), dp(4), dp(2));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.parseColor("#1D1628"));
        bg.setCornerRadius(dp(9));
        bg.setStroke(dp(1), Color.parseColor(strokeHex));
        b.setBackground(bg);
        return b;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private void ensureGlassActivityOnExternalDisplay(boolean forceBringToFront) {
        try {
            if (mDisplayManager == null) return;
            Display target = null;
            for (Display d : mDisplayManager.getDisplays()) {
                if (d != null && d.isValid() && d.getDisplayId() != Display.DEFAULT_DISPLAY) {
                    target = d;
                    Display.Mode m = d.getMode();
                    if (m != null && (m.getPhysicalWidth() >= 3840 || m.getPhysicalHeight() >= 3840)) {
                        break;
                    }
                }
            }
            if (target == null) return;
            boolean glassShowing = PikaGlassActivity.isShowingOnGlasses();
            if (forceBringToFront || !glassShowing || target.getDisplayId() != mLastLaunchedDisplayId) {
                mLastLaunchedDisplayId = target.getDisplayId();
                Intent gi = new Intent(this, PikaGlassActivity.class);
                gi.putExtra("common_service_params", PikaNative.getServiceParamsCached());
                gi.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                        | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                ActivityOptions opts = ActivityOptions.makeBasic();
                if (Build.VERSION.SDK_INT >= 26) {
                    opts.setLaunchDisplayId(target.getDisplayId());
                }
                startActivity(gi, opts.toBundle());
            }
        } catch (Throwable t) {
            Log.e(TAG, "ensureGlassActivityOnExternalDisplay failed", t);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        mResumed = true;
        if (mSensorManager != null && mRotSensor != null) {
            mSensorManager.registerListener(this, mRotSensor, SensorManager.SENSOR_DELAY_GAME);
        }
        mHandler.removeCallbacks(mStatusUpdater);
        mHandler.post(mStatusUpdater);
        ensureGlassActivityOnExternalDisplay(false);
    }

    @Override
    protected void onPause() {
        mResumed = false;
        super.onPause();
        if (mSensorManager != null) {
            mSensorManager.unregisterListener(this);
        }
        mHandler.removeCallbacks(mStatusUpdater);
    }

    @Override
    protected void onDestroy() {
        if (mReceiversRegistered) {
            try {
                unregisterReceiver(mUsbReceiver);
            } catch (Throwable ignored) {
            }
            mReceiversRegistered = false;
        }
        if (mDisplayManager != null) {
            mDisplayManager.unregisterDisplayListener(this);
        }
        if (sControlInstance == this) {
            sControlInstance = null;
        }
        if (!PikaGlassActivity.isShowingOnGlasses()) {
            PikaVoiceCommander.forceStop();
        }
        super.onDestroy();
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        if (event == null || !PikaNative.isLoaded()) return;
        if (event.sensor.getType() == Sensor.TYPE_GAME_ROTATION_VECTOR
                || event.sensor.getType() == Sensor.TYPE_ROTATION_VECTOR) {
            float[] q = new float[4];
            SensorManager.getQuaternionFromVector(q, event.values);
            PikaNative.nativeOnSensorQuaternion(q[1], q[2], q[3], q[0]);
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }

    @Override
    public void onDisplayAdded(int displayId) {
        ensureGlassActivityOnExternalDisplay(false);
    }

    @Override
    public void onDisplayRemoved(int displayId) {
        if (displayId == mLastLaunchedDisplayId) {
            mLastLaunchedDisplayId = -1;
        }
    }

    @Override
    public void onDisplayChanged(int displayId) {
        ensureGlassActivityOnExternalDisplay(false);
    }
}
