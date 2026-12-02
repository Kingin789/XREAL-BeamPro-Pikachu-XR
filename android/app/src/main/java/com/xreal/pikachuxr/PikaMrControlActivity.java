package com.xreal.pikachuxr;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.ActivityOptions;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.view.KeyEvent;
import android.view.View;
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
    private Button mHandSwitchBtn;
    private int mLastHandSwitchKey = -99;
    private boolean mPendingEnableHandCv = false;
    private Button mEcOptionBtn;
    private int mLastEcPrefState = -1;
    private Button mRenderModeBtn;
    private int mLastRenderModeState = -1;
    private Button mPhoneOrMirrorBtn;
    private boolean mGyroRegistered = false;
    private boolean mAutoMirrorChecked = false;
    private int mBuiltLang = -1;
    private static volatile boolean sXrealOneGuideShownOnce = false;
    private Button mHomeBattleBtn;
    private int mLastBattleActiveState = -1;
    private Button mPlayerSpeciesBtn;
    private Button mEnemySpeciesBtn;
    private final Button[] mBattleMoveBtns = new Button[4];
    private final int[] mLastBattleMoveIds = new int[]{-1, -1, -1, -1};
    private int mLastPlayerSpecies = -1;
    private int mLastEnemySpecies = -1;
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

    public static PikaMrControlActivity getActiveInstance() {
        final PikaMrControlActivity inst = sControlInstance;
        return (inst != null && !inst.isFinishing()) ? inst : null;
    }

    public static void dismissActivePresentation() {
        PikaGlassPresentation.dismissAll();
    }

    public static void notifyXrealOneDetectedFromAnyThread(final String reason) {
        final PikaMrControlActivity inst = sControlInstance;
        if (inst == null || inst.isFinishing()) return;
        inst.runOnUiThread(() -> inst.showXrealOneModeGuideIfNeeded(reason));
    }

    private void showXrealOneModeGuideIfNeeded(String reason) {
        if (sXrealOneGuideShownOnce || isFinishing()) return;
        sXrealOneGuideShownOnce = true;
        int lang = PikaI18n.getLang(this);
        try {
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(PikaI18n.xrealOneDialogTitle(lang))
                    .setMessage(PikaI18n.xrealOneDialogMsg(lang, reason))
                    .setPositiveButton(PikaI18n.btnRenderMode(lang, PikaNative.DISPLAY_MODE_SINGLE_2D), (d, w) -> {
                        PikaNative.setDisplayRenderMode(PikaMrControlActivity.this, PikaNative.DISPLAY_MODE_SINGLE_2D);
                        mLastRenderModeState = -1;
                        syncHighlightState();
                    })
                    .setNeutralButton(PikaI18n.closeLabel(lang), null)
                    .show();
        } catch (Throwable ignored) {
        }
    }

    private final BroadcastReceiver mUsbReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) return;
            String action = intent.getAction();
            if (ACTION_USB_PERMISSION.equals(action)) {
                mUsbPromptInFlight = false;
                boolean granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);
                Log.i(TAG, "XREAL USB 0x3318 permission result: granted=" + granted);
                if (granted) ensureXrealUsbPermissionsAndRetry();
            } else if (UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(action)) {
                mHandler.postDelayed(() -> {
                    ensureGlassActivityOnExternalDisplay(true);
                    ensureXrealUsbPermissionsAndRetry();
                }, 350L);
            }
        }
    };

    public static void ensureVisibleOnPhoneDisplay(Context ctx, int alreadyLaunchedExtDisplayId) {
        ensureVisibleOnPhoneDisplay(ctx, null, alreadyLaunchedExtDisplayId);
    }

    public static void ensureVisibleOnPhoneDisplay(Context ctx, Intent srcIntent, int alreadyLaunchedExtDisplayId) {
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
            boolean fromActivity = (ctx instanceof Activity);
            Context launchCtx = fromActivity ? ctx : ctx.getApplicationContext();
            Intent ci = new Intent(launchCtx, PikaMrControlActivity.class);
            if (srcIntent != null && srcIntent.getExtras() != null) {
                ci.putExtras(srcIntent.getExtras());
            }
            String sp = PikaNative.getServiceParamsCached();
            if (sp != null && !sp.isEmpty()) {
                ci.putExtra("common_service_params", sp);
            }
            if (alreadyLaunchedExtDisplayId > 0) {
                ci.putExtra("glass_already_launched_display", alreadyLaunchedExtDisplayId);
            }
            ci.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
            if (!fromActivity) {
                ci.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            }
            if (Build.VERSION.SDK_INT >= 26) {
                ActivityOptions opts = ActivityOptions.makeBasic();
                opts.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
                launchCtx.startActivity(ci, opts.toBundle());
            } else {
                launchCtx.startActivity(ci);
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

    private void onLanguageSwitched() {
        mLastHighlightedAnim = -1;
        mLastHighlightedForm = -1;
        mLastSpatialModeState = -1;
        mLastHandSwitchKey = -99;
        mLastEcPrefState = -1;
        mLastRenderModeState = -1;
        mLastBattleActiveState = -1;
        mLastPlayerSpecies = -1;
        mLastEnemySpecies = -1;
        for (int i = 0; i < mLastBattleMoveIds.length; i++) mLastBattleMoveIds[i] = -1;
        buildCompanionUi();
    }

    private void syncHighlightState() {
        if (!PikaNative.isLoaded()) return;
        int lang = PikaI18n.getLang(this);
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
            mAutoCycleBtn.setText(PikaI18n.btnAutoCycle(lang, autoCyc));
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
            mSpatialModeBtn.setText(PikaI18n.btnSpatialMode(lang, isSp));
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(Color.parseColor(isSp ? "#123D2B" : "#261B3B"));
            bg.setCornerRadius(dp(9));
            bg.setStroke(dp(2), Color.parseColor(isSp ? "#4EF8A0" : "#8CC8FF"));
            mSpatialModeBtn.setBackground(bg);
        }

        boolean handOn = PikaNative.nativeIsHandTrackingEnabled();
        int handCnt = handOn ? PikaNative.nativeGetTrackedHandCount() : 0;
        int handKey = (handOn ? 10 : 0) + handCnt;
        if (mHandSwitchBtn != null && handKey != mLastHandSwitchKey) {
            mLastHandSwitchKey = handKey;
            mHandSwitchBtn.setText(PikaI18n.btnHandSwitch(lang, handOn, handCnt));
            if (!handOn) {
                GradientDrawable hbg = new GradientDrawable();
                hbg.setColor(Color.parseColor("#11182B"));
                hbg.setCornerRadius(dp(9));
                hbg.setStroke(dp(1), Color.parseColor("#68B8A8"));
                mHandSwitchBtn.setBackground(hbg);
                mHandSwitchBtn.setTextColor(Color.WHITE);
            } else {
                GradientDrawable hbg = new GradientDrawable();
                hbg.setColor(Color.parseColor("#143832"));
                hbg.setCornerRadius(dp(9));
                hbg.setStroke(dp(2), Color.parseColor("#58FFD0"));
                mHandSwitchBtn.setBackground(hbg);
                mHandSwitchBtn.setTextColor(Color.parseColor("#D8FFF4"));
            }
        }

        int ecState = PikaNative.isPreferNoElectrochromic(this) ? 1 : 0;
        if (mEcOptionBtn != null && ecState != mLastEcPrefState) {
            mLastEcPrefState = ecState;
            boolean noEc = (ecState == 1);
            mEcOptionBtn.setText(PikaI18n.btnElectrochromic(lang, noEc, false));
            GradientDrawable ecBg = new GradientDrawable();
            ecBg.setColor(Color.parseColor(noEc ? "#2B2410" : "#181528"));
            ecBg.setCornerRadius(dp(9));
            ecBg.setStroke(dp(noEc ? 2 : 1), Color.parseColor(noEc ? "#FFE258" : "#8098B8"));
            mEcOptionBtn.setBackground(ecBg);
            mEcOptionBtn.setTextColor(Color.parseColor(noEc ? "#FFF8C8" : "#D4E0F0"));
        }

        int rMode = PikaNative.getDisplayRenderMode(this);
        if (mRenderModeBtn != null && rMode != mLastRenderModeState) {
            mLastRenderModeState = rMode;
            String mCol = (rMode == 0) ? "#58E8FF" : (rMode == 1 ? "#B89CFF" : "#52FA9E");
            mRenderModeBtn.setText(PikaI18n.btnRenderMode(lang, rMode));
            GradientDrawable mBg = new GradientDrawable();
            mBg.setColor(Color.parseColor(rMode == 2 ? "#143024" : "#162034"));
            mBg.setCornerRadius(dp(9));
            mBg.setStroke(dp(2), Color.parseColor(mCol));
            mRenderModeBtn.setBackground(mBg);
        }

        if (mPhoneOrMirrorBtn != null) {
            boolean mirrorHost = PikaEntryActivity.isMirrorOnlyGlassHost(this);
            mPhoneOrMirrorBtn.setText(PikaI18n.btnPhoneOrMirror(lang, mirrorHost));
        }

        boolean battleOn = PikaNative.nativeIsBattleActive();
        int bState = battleOn ? 1 : 0;
        if (mHomeBattleBtn != null && bState != mLastBattleActiveState) {
            mLastBattleActiveState = bState;
            mHomeBattleBtn.setText(PikaI18n.btnBattleToggle(lang, battleOn, false));
            GradientDrawable bbg = new GradientDrawable();
            bbg.setColor(Color.parseColor(battleOn ? "#4A1522" : "#38160E"));
            bbg.setCornerRadius(dp(9));
            bbg.setStroke(dp(2), Color.parseColor(battleOn ? "#FF8FA8" : "#FF7838"));
            mHomeBattleBtn.setBackground(bbg);
        }
        PikaVoiceCommander.syncWithBattleState(getApplicationContext(), battleOn);
        if (mBattlePanel != null) {
            int wantVis = battleOn ? android.view.View.VISIBLE : android.view.View.GONE;
            if (mBattlePanel.getVisibility() != wantVis) {
                mBattlePanel.setVisibility(wantVis);
            }
        }
        if (battleOn) {
            if (mVoiceStatusView != null) {
                mVoiceStatusView.setText(PikaVoiceCommander.getVoiceStatusLine());
            }
            String[] spLabels = PikaI18n.getBattleSpeciesLabels(lang);
            String[] mvLabels = PikaI18n.getBattleMoveShortLabels(lang);
            int pSp = PikaNative.nativeGetBattleSpecies(0);
            int eSp = PikaNative.nativeGetBattleSpecies(1);
            if (mPlayerSpeciesBtn != null && pSp != mLastPlayerSpecies
                    && pSp >= 0 && pSp < spLabels.length) {
                mLastPlayerSpecies = pSp;
                mPlayerSpeciesBtn.setText("🔄 " + PikaI18n.allyPrefix(lang) + spLabels[pSp]);
            }
            if (mEnemySpeciesBtn != null && eSp != mLastEnemySpecies
                    && eSp >= 0 && eSp < spLabels.length) {
                mLastEnemySpecies = eSp;
                mEnemySpeciesBtn.setText("🔄 " + PikaI18n.enemyPrefix(lang) + spLabels[eSp]);
            }
            for (int s = 0; s < 4; s++) {
                Button mb = mBattleMoveBtns[s];
                if (mb == null) continue;
                int mid = PikaNative.nativeGetBattleMoveId(s);
                if (mid != mLastBattleMoveIds[s] && mid >= 0 && mid < mvLabels.length) {
                    mLastBattleMoveIds[s] = mid;
                    mb.setText(mvLabels[mid]);
                    GradientDrawable bg = new GradientDrawable();
                    bg.setColor(Color.parseColor("#1D1628"));
                    bg.setCornerRadius(dp(9));
                    bg.setStroke(dp(1), Color.parseColor(PikaNative.BATTLE_MOVE_STROKE_HEX[mid]));
                    mb.setBackground(bg);
                }
            }
        }
    }

    private final Runnable mStatusUpdater = new Runnable() {
        @Override
        public void run() {
            if (PikaNative.isLoaded()) {
                if (mStatusView != null) {
                    mStatusView.setText(PikaI18n.localizeNativeStatus(
                            PikaNative.nativeGetStatusText(), PikaI18n.getLang(PikaMrControlActivity.this)));
                }
                syncHighlightState();
            }
            mHandler.postDelayed(this, 180L);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        PikaDiagnostics.installCrashGuard(this);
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
            mRotSensor = PikaGamepad.selectSafePhoneRotationSensor(mSensorManager);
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
            if (Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.CAMERA}, REQ_CAMERA_PERM);
                return;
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
        if (mPendingEnableHandCv && PikaNative.isLoaded()
                && (Build.VERSION.SDK_INT < 23
                || checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED)) {
            mPendingEnableHandCv = false;
            ensureGlassActivityOnExternalDisplay(false);
            PikaGlassActivity.retryInitIfActive();
            PikaNative.nativeSetHandTrackingEnabled(true);
            mLastHandSwitchKey = -99;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 6);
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
        final int lang = PikaI18n.getLang(this);
        mBuiltLang = lang;
        mLastAutoCycle = PikaNative.isLoaded() && PikaNative.nativeIsAutoCycle();

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#110D1A"));
        int pad = dp(10);
        root.setPadding(pad, dp(14), pad, dp(8));

        // 1. Header + Top-Right Language (🌐), Auto-Save Screenshot (📸) & Copy Log (📋)
        LinearLayout headerRow = new LinearLayout(this);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL);
        headerRow.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView title = new TextView(this);
        title.setText(PikaI18n.headerTitle(lang));
        title.setTextColor(Color.parseColor("#FFE24A"));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.0f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
        title.setLayoutParams(titleLp);
        headerRow.addView(title);

        Button btnLang = createStyledButton(PikaI18n.LANG_PILL_LABELS[lang], "#FFE066", 10.2f);
        btnLang.setPadding(dp(6), dp(2), dp(6), dp(2));
        LinearLayout.LayoutParams lgLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(31));
        lgLp.rightMargin = dp(4);
        btnLang.setLayoutParams(lgLp);
        btnLang.setOnClickListener(v -> PikaI18n.showLanguageDialog(PikaMrControlActivity.this, this::onLanguageSwitched));
        headerRow.addView(btnLang);

        Button btnShot = createStyledButton(PikaI18n.btnScreenshot(lang), "#FF8AD8", 10.2f);
        btnShot.setPadding(dp(6), dp(2), dp(6), dp(2));
        LinearLayout.LayoutParams shotLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(31));
        shotLp.rightMargin = dp(4);
        btnShot.setLayoutParams(shotLp);
        btnShot.setOnClickListener(v -> PikaScreenshotHelper.captureFromController(PikaMrControlActivity.this, root));
        headerRow.addView(btnShot);

        Button btnCopyDiag = createStyledButton(PikaI18n.btnCopyLog(lang), "#58F2FF", 10.2f);
        btnCopyDiag.setPadding(dp(6), dp(2), dp(6), dp(2));
        btnCopyDiag.setLayoutParams(new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(31)));
        btnCopyDiag.setOnClickListener(v -> PikaDiagnostics.copyAndShowDialog(PikaMrControlActivity.this));
        headerRow.addView(btnCopyDiag);
        root.addView(headerRow);

        // 2. Top System Row
        LinearLayout sysRow = new LinearLayout(this);
        sysRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams srLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        srLp.topMargin = dp(4);
        sysRow.setLayoutParams(srLp);

        Button btnRebind = createStyledButton(PikaI18n.btnRebind3D(lang), "#46F098", 11.0f);
        LinearLayout.LayoutParams s1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.95f);
        s1Lp.rightMargin = dp(4);
        btnRebind.setLayoutParams(s1Lp);
        btnRebind.setOnClickListener(v -> {
            mLastLaunchedDisplayId = -1;
            ensureGlassActivityOnExternalDisplay(true);
            PikaGlassActivity.retryInitIfActive();
        });
        sysRow.addView(btnRebind);

        boolean initMirrorHost = PikaEntryActivity.isMirrorOnlyGlassHost(this);
        mPhoneOrMirrorBtn = createStyledButton(PikaI18n.btnPhoneOrMirror(lang, initMirrorHost), "#88C8FF", 10.8f);
        LinearLayout.LayoutParams s2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.04f);
        s2Lp.rightMargin = dp(4);
        mPhoneOrMirrorBtn.setLayoutParams(s2Lp);
        mPhoneOrMirrorBtn.setOnClickListener(v -> {
            Intent mi = new Intent(this, MainActivity.class);
            mi.putExtra("force_phone_3d", true);
            if (PikaEntryActivity.isMirrorOnlyGlassHost(this)) {
                mi.putExtra("mirror_glass_mode", true);
            }
            startActivity(mi);
        });
        sysRow.addView(mPhoneOrMirrorBtn);

        Button btnUiToggle = createStyledButton(PikaI18n.btnGlassUi(lang), "#FFE066", 11.0f);
        LinearLayout.LayoutParams s3Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.85f);
        s3Lp.rightMargin = dp(4);
        btnUiToggle.setLayoutParams(s3Lp);
        btnUiToggle.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(100); // Toggle spatial UI
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });
        sysRow.addView(btnUiToggle);

        Button btnExit = createStyledButton(PikaI18n.btnExitAr(lang), "#FF5874", 11.0f);
        LinearLayout.LayoutParams s4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.95f);
        btnExit.setLayoutParams(s4Lp);
        btnExit.setOnClickListener(v -> PikaGlassActivity.finishGlassSessionAndReturnToAr(PikaMrControlActivity.this));
        sysRow.addView(btnExit);
        root.addView(sysRow);

        // 2B. Scoped Per-App Electrochromic Option + 3-Mode Glasses Display Switcher
        LinearLayout optRow = new LinearLayout(this);
        optRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams optLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34));
        optLp.topMargin = dp(4);
        optRow.setLayoutParams(optLp);

        mEcOptionBtn = createStyledButton(PikaI18n.btnElectrochromic(lang, PikaNative.isPreferNoElectrochromic(this), false), "#FFE258", 10.0f);
        LinearLayout.LayoutParams ecLp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1.48f);
        ecLp.rightMargin = dp(4);
        mEcOptionBtn.setLayoutParams(ecLp);
        mEcOptionBtn.setOnClickListener(v -> {
            boolean nextNoEc = !PikaNative.isPreferNoElectrochromic(PikaMrControlActivity.this);
            PikaNative.setPreferNoElectrochromic(PikaMrControlActivity.this, nextNoEc);
            mLastEcPrefState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | (nextNoEc ? 6 : 3));
        });
        optRow.addView(mEcOptionBtn);

        mRenderModeBtn = createStyledButton(PikaI18n.btnRenderMode(lang, PikaNative.getDisplayRenderMode(this)), "#58E8FF", 10.2f);
        mRenderModeBtn.setLayoutParams(new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 0.92f));
        mRenderModeBtn.setOnClickListener(v -> {
            int nextMode = (PikaNative.getDisplayRenderMode(PikaMrControlActivity.this) + 1) % 3;
            PikaNative.setDisplayRenderMode(PikaMrControlActivity.this, nextMode);
            mLastRenderModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | (nextMode + 1));
        });
        optRow.addView(mRenderModeBtn);
        root.addView(optRow);

        // 3. 4 Character & Non-Humanoid Rig Switcher Row
        LinearLayout formRow = new LinearLayout(this);
        formRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams frLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        frLp.topMargin = dp(4);
        formRow.setLayoutParams(frLp);

        String[] formLabels = PikaI18n.formLabels(lang, false);
        String[] formCols   = {"#FFE042", "#FF78B4", "#FFB028", "#48E8FF"};
        for (int f = 0; f < 4; f++) {
            final int fid = f;
            Button fb = createStyledButton(formLabels[f], formCols[f], 10.6f);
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

        Button btnPrev = createStyledButton(PikaI18n.btnPrevAnim(lang), "#FFD648", 11.0f);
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

        mAutoCycleBtn = createStyledButton(PikaI18n.btnAutoCycle(lang, mLastAutoCycle), "#FFD648", 10.8f);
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

        Button btnNext = createStyledButton(PikaI18n.btnNextAnim(lang), "#FFD648", 11.0f);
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

        final Button btnHand = createStyledButton(PikaI18n.btnHandStyle(lang, mHandVisMode), "#9AE6FF", 10.6f);
        LinearLayout.LayoutParams p4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.72f);
        btnHand.setLayoutParams(p4Lp);
        btnHand.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            mHandVisMode = (mHandVisMode + 1) % 3;
            PikaNative.nativeSetHandVisMode(mHandVisMode);
            btnHand.setText(PikaI18n.btnHandStyle(PikaI18n.getLang(PikaMrControlActivity.this), mHandVisMode));
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 3);
        });
        stepRow.addView(btnHand);
        root.addView(stepRow);

        // 4B. Room-Scale Environment Pet Bar
        LinearLayout envRow = new LinearLayout(this);
        envRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams envLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        envLp.topMargin = dp(4);
        envRow.setLayoutParams(envLp);

        mSpatialModeBtn = createStyledButton(PikaI18n.btnSpatialMode(lang, true), "#4EF8A0", 10.4f);
        LinearLayout.LayoutParams e1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.08f);
        e1Lp.rightMargin = dp(4);
        mSpatialModeBtn.setLayoutParams(e1Lp);
        mSpatialModeBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(3);
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 1);
        });
        envRow.addView(mSpatialModeBtn);

        Button btnPalm = createStyledButton(PikaI18n.btnSummonPalm(lang), "#FFE066", 10.4f);
        LinearLayout.LayoutParams e2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        e2Lp.rightMargin = dp(4);
        btnPalm.setLayoutParams(e2Lp);
        btnPalm.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(6);
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 106);
        });
        envRow.addView(btnPalm);

        Button btnJump = createStyledButton(PikaI18n.btnJumpFurniture(lang), "#74F0FF", 10.4f);
        LinearLayout.LayoutParams e3Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        e3Lp.rightMargin = dp(4);
        btnJump.setLayoutParams(e3Lp);
        btnJump.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(204);
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (1 << 8) | 107);
        });
        envRow.addView(btnJump);

        Button btnFurn = createStyledButton(PikaI18n.btnBuildFurniture(lang), "#FF9AD5", 10.2f);
        LinearLayout.LayoutParams e4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.96f);
        btnFurn.setLayoutParams(e4Lp);
        btnFurn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(201);
            mLastSpatialModeState = -1;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 4);
        });
        envRow.addView(btnFurn);
        root.addView(envRow);

        // 4C. Gesture Switch + Direct Home Battle Button + Play Drawer
        LinearLayout playHeaderRow = new LinearLayout(this);
        playHeaderRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams phLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(37));
        phLp.topMargin = dp(4);
        playHeaderRow.setLayoutParams(phLp);

        final String collapsedLabel = PikaI18n.btnPlayDrawer(lang, false, false);
        final String expandedLabel  = PikaI18n.btnPlayDrawer(lang, true, false);

        mHandSwitchBtn = createStyledButton(PikaI18n.btnHandSwitch(lang, false, 0), "#68B8A8", 10.4f);
        LinearLayout.LayoutParams hsLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.08f);
        hsLp.rightMargin = dp(4);
        mHandSwitchBtn.setLayoutParams(hsLp);
        mHandSwitchBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            boolean curOn = PikaNative.nativeIsHandTrackingEnabled();
            if (!curOn && Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                mPendingEnableHandCv = true;
                requestPermissions(new String[]{Manifest.permission.CAMERA}, REQ_CAMERA_PERM);
                return;
            }
            ensureGlassActivityOnExternalDisplay(false);
            if (!PikaNative.nativeIsPerceptionActive()) {
                PikaGlassActivity.retryInitIfActive();
            }
            boolean nextOn = !curOn;
            PikaNative.nativeSetHandTrackingEnabled(nextOn);
            mLastHandSwitchKey = -99;
            syncHighlightState();
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | (nextOn ? 6 : 3));
        });
        playHeaderRow.addView(mHandSwitchBtn);

        mHomeBattleBtn = createStyledButton(PikaI18n.btnBattleToggle(lang, false, false), "#FF7838", 10.6f);
        LinearLayout.LayoutParams hbLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.04f);
        hbLp.rightMargin = dp(4);
        mHomeBattleBtn.setLayoutParams(hbLp);
        playHeaderRow.addView(mHomeBattleBtn);

        final Button btnPlayToggle = createStyledButton(collapsedLabel, "#FFE066", 10.4f);
        btnPlayToggle.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.88f));
        playHeaderRow.addView(btnPlayToggle);
        root.addView(playHeaderRow);

        final LinearLayout playRow = new LinearLayout(this);
        playRow.setOrientation(LinearLayout.HORIZONTAL);
        playRow.setVisibility(android.view.View.GONE);
        LinearLayout.LayoutParams plLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(38));
        plLp.topMargin = dp(4);
        playRow.setLayoutParams(plLp);

        mHomeBattleBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            if (Build.VERSION.SDK_INT >= 23
                    && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_CAMERA_PERM);
            }
            ensureGlassActivityOnExternalDisplay(false);
            PikaNative.nativeTriggerUiAction(210);
            playRow.setVisibility(android.view.View.GONE);
            btnPlayToggle.setText(collapsedLabel);
            mLastBattleActiveState = -1;
            syncHighlightState();
        });

        btnPlayToggle.setOnClickListener(v -> {
            boolean openNow = (playRow.getVisibility() != android.view.View.VISIBLE);
            playRow.setVisibility(openNow ? android.view.View.VISIBLE : android.view.View.GONE);
            btnPlayToggle.setText(openNow ? expandedLabel : collapsedLabel);
            PikaNative.dispatchFeedback(getApplicationContext(), (7 << 8) | 1);
        });

        Button btnFeed = createStyledButton(PikaI18n.btnFeedFood(lang), "#FF85A8", 10.8f);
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

        Button btnBattle = createStyledButton(PikaI18n.btnBattleToggle(lang, false, false), "#FF7838", 10.8f);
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

        Button btnFetch = createStyledButton(PikaI18n.btnThrowBall(lang), "#FFE047", 10.8f);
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

        // 4D. Dynamic Pokémon Turn-Based Battle Deck + Live Voice Command Monitor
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
        mVoiceStatusView.setText(PikaI18n.voiceListeningPrompt(lang));
        mVoiceStatusView.setTextColor(Color.parseColor("#FFE892"));
        mVoiceStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        mVoiceStatusView.setTypeface(Typeface.DEFAULT_BOLD);
        mBattlePanel.addView(mVoiceStatusView);

        // Symmetric 5-Pokémon Roster Switcher + Rematch / Exit Row
        LinearLayout rosterRow = new LinearLayout(this);
        rosterRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rrLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(34));
        rrLp.topMargin = dp(4);
        rosterRow.setLayoutParams(rrLp);

        String[] spInit = PikaI18n.getBattleSpeciesLabels(lang);
        mPlayerSpeciesBtn = createStyledButton("🔄 " + PikaI18n.allyPrefix(lang) + spInit[0], "#FFE047", 10.0f);
        mPlayerSpeciesBtn.setPadding(dp(3), dp(1), dp(3), dp(1));
        LinearLayout.LayoutParams psLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.25f);
        psLp.rightMargin = dp(4);
        mPlayerSpeciesBtn.setLayoutParams(psLp);
        mPlayerSpeciesBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(214);
            mLastPlayerSpecies = -1;
            syncHighlightState();
        });
        rosterRow.addView(mPlayerSpeciesBtn);

        mEnemySpeciesBtn = createStyledButton("🔄 " + PikaI18n.enemyPrefix(lang) + spInit[1], "#FF7838", 10.0f);
        mEnemySpeciesBtn.setPadding(dp(3), dp(1), dp(3), dp(1));
        LinearLayout.LayoutParams esLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.25f);
        esLp.rightMargin = dp(4);
        mEnemySpeciesBtn.setLayoutParams(esLp);
        mEnemySpeciesBtn.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(215);
            mLastEnemySpecies = -1;
            syncHighlightState();
        });
        rosterRow.addView(mEnemySpeciesBtn);

        Button btnRematch = createStyledButton(PikaI18n.btnRematchShort(lang), "#4EF89E", 10.0f);
        btnRematch.setPadding(dp(2), dp(1), dp(2), dp(1));
        LinearLayout.LayoutParams rmLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.78f);
        rmLp.rightMargin = dp(4);
        btnRematch.setLayoutParams(rmLp);
        btnRematch.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(212);
            syncHighlightState();
        });
        rosterRow.addView(btnRematch);

        Button btnLeaveBattle = createStyledButton(PikaI18n.btnLeaveShort(lang), "#FF8FA8", 10.0f);
        btnLeaveBattle.setPadding(dp(2), dp(1), dp(2), dp(1));
        LinearLayout.LayoutParams lbLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.78f);
        btnLeaveBattle.setLayoutParams(lbLp);
        btnLeaveBattle.setOnClickListener(v -> {
            if (!PikaNative.isLoaded()) return;
            PikaNative.nativeTriggerUiAction(211);
            syncHighlightState();
        });
        rosterRow.addView(btnLeaveBattle);
        mBattlePanel.addView(rosterRow);

        // Dynamic 4-Slot Equipped Move Row
        LinearLayout moveRow = new LinearLayout(this);
        moveRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams mrLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(36));
        mrLp.topMargin = dp(4);
        moveRow.setLayoutParams(mrLp);

        String[] mvInit   = PikaI18n.getBattleMoveShortLabels(lang);
        int[] mvDefIdx    = {0, 6, 7, 5};
        String[] mvCols   = {"#FFE042", "#8CF0FF", "#D8E4F8", "#FF58D8"};
        for (int mi = 0; mi < 4; mi++) {
            final int mIdx = mi;
            Button mb = createStyledButton(mvInit[mvDefIdx[mi]], mvCols[mi], 10.0f);
            mBattleMoveBtns[mi] = mb;
            mb.setPadding(dp(2), dp(1), dp(2), dp(1));
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
            if (mi < 3) mlp.rightMargin = dp(4);
            mb.setLayoutParams(mlp);
            mb.setOnClickListener(v -> {
                if (!PikaNative.isLoaded()) return;
                PikaNative.nativeUseBattleMove(mIdx);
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

        String[] actShorts = PikaI18n.getShortActionLabels(lang);
        GridLayout grid = new GridLayout(this);
        grid.setColumnCount(4);
        for (int i = 0; i < 24; i++) {
            final int animIdx = i;
            Button ab = createStyledButton(actShorts[i], "#5E5278", 10.2f);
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

        String[] exprLabels = PikaI18n.exprLabels(lang);
        int[] exprVals      = {-1, 0, 1, 2, 3, 4};
        for (int e = 0; e < exprLabels.length; e++) {
            final int ev = exprVals[e];
            final int exprIdx = e + 1;
            Button eb = createStyledButton(exprLabels[e], "#B89CFF", 9.4f);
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
        mStatusView.setText(PikaI18n.localizeNativeStatus(
                PikaNative.isLoaded() ? PikaNative.nativeGetStatusText() : "", lang));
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
        tpHint.setText(PikaI18n.trackpadHint(lang));
        tpHint.setTextColor(Color.parseColor("#F5E6B8"));
        tpHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.6f);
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

    private void dismissPresentationCleanly() {
        PikaGlassPresentation.dismissIfOwnedBy(this);
    }

    private void syncPhoneGyroListenerForExternalGlasses() {
        if (mSensorManager == null || mRotSensor == null) return;
        boolean hasExt = PikaEntryActivity.hasExternalXrealDisplay(this);
        if (PikaNative.isLoaded()) {
            PikaNative.nativeSetExternalGlassesConnected(hasExt);
        }
        if (hasExt || !mResumed) {
            if (mGyroRegistered) {
                try {
                    mSensorManager.unregisterListener(this);
                } catch (Throwable ignored) {
                }
                mGyroRegistered = false;
            }
        } else if (!mGyroRegistered) {
            try {
                mSensorManager.registerListener(this, mRotSensor, SensorManager.SENSOR_DELAY_GAME);
                mGyroRegistered = true;
            } catch (Throwable ignored) {
            }
        }
    }

    private boolean isPortedEvaproNebulaInstalled() {
        try {
            getPackageManager().getPackageInfo("com.xreal.evapro.nebula", 0);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private final Runnable mBalFallbackCheck = new Runnable() {
        @Override
        public void run() {
            if (isFinishing() || isDestroyed()) return;
            if (PikaGlassActivity.isShowingOnGlasses() || PikaGlassPresentation.isShowingOnGlasses()) {
                return;
            }
            Display target = PikaEntryActivity.findPhysicalExternalDisplay(PikaMrControlActivity.this);
            if (target != null && target.isValid()) {
                PikaDiagnostics.recordBreadcrumb("800ms BAL fallback -> attaching PikaGlassPresentation on disp="
                        + target.getDisplayId());
                Log.w(TAG, "[BAL Fallback] PikaGlassActivity not resumed in 800ms -> attaching PikaGlassPresentation");
                if (PikaGlassPresentation.showOrUpdate(
                        PikaMrControlActivity.this, target, PikaNative.getServiceParamsCached(), false)) {
                    mLastLaunchedDisplayId = target.getDisplayId();
                }
            }
        }
    };

    private void ensureGlassActivityOnExternalDisplay(boolean forceBringToFront) {
        if (isFinishing() || isDestroyed()) return;
        try {
            Display target = PikaEntryActivity.findPhysicalExternalDisplay(this);
            syncPhoneGyroListenerForExternalGlasses();

            if (target == null || !target.isValid()) {
                mHandler.removeCallbacks(mBalFallbackCheck);
                dismissPresentationCleanly();
                // Mirror-only DP host fallback (e.g. Samsung Galaxy Z Flip6 without secondary display):
                // automatically jump once to single-screen landscape AR mirror mode so glasses show 3D Pikachu!
                if (!mAutoMirrorChecked && PikaEntryActivity.isMirrorOnlyGlassHost(this)) {
                    mAutoMirrorChecked = true;
                    PikaDiagnostics.recordBreadcrumb("Mirror-only USB 0x3318 host -> routing MainActivity mirror_glass_mode");
                    Intent mi = new Intent(this, MainActivity.class);
                    mi.putExtra("force_phone_3d", true);
                    mi.putExtra("mirror_glass_mode", true);
                    startActivity(mi);
                    finish();
                }
                return;
            }

            int extId = target.getDisplayId();
            boolean beamPro = PikaEntryActivity.isGenuineXrealBeamProDevice();
            String sp = PikaNative.getServiceParamsCached();

            // 1. Genuine XREAL Beam Pro ("eva" / X4000): NEVER start full-screen Activity on external display
            //    (would displace NRShadowActivity & trigger Sys2038 / break 6DoF IPC). Always use Presentation!
            if (beamPro) {
                PikaGlassActivity.retireIfActive();
                if (PikaGlassPresentation.showOrUpdate(this, target, sp, forceBringToFront)) {
                    mLastLaunchedDisplayId = extId;
                }
                return;
            }

            // Never re-fire startActivity when glasses view is already showing (preserves Bluetooth/USB Gamepad focus!)
            boolean actShowing = PikaGlassActivity.isShowingOnGlasses() && (extId == mLastLaunchedDisplayId);
            boolean presShowing = PikaGlassPresentation.isShowingOnGlasses()
                    && (PikaGlassPresentation.getActiveDisplayId() == extId);
            if (!forceBringToFront && (actShowing || presShowing)) {
                return;
            }

            // 2. Non-Beam-Pro Phone with ported com.xreal.evapro.nebula (e.g. OnePlus 13):
            //    Launch opaque PikaGlassActivity on extId to push LaunchSpaceAcrivity into onStop() & release USB Interface 2,
            //    with an automatic 800ms BAL watchdog fallback to PikaGlassPresentation!
            if (isPortedEvaproNebulaInstalled()) {
                try {
                    PikaGlassPresentation.dismissAll();
                    mLastLaunchedDisplayId = extId;
                    Intent gi = new Intent(this, PikaGlassActivity.class);
                    if (sp != null && !sp.isEmpty()) {
                        gi.putExtra("common_service_params", sp);
                    }
                    gi.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                            | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                            | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                    ActivityOptions opts = ActivityOptions.makeBasic();
                    if (Build.VERSION.SDK_INT >= 26) {
                        opts.setLaunchDisplayId(extId);
                    }
                    startActivity(gi, opts.toBundle());
                    mHandler.removeCallbacks(mBalFallbackCheck);
                    mHandler.postDelayed(mBalFallbackCheck, 800L);
                    Log.i(TAG, "[Ported NebulaOS] Launched PikaGlassActivity on external displayId=" + extId + " (+800ms BAL guard)");
                    return;
                } catch (Throwable actErr) {
                    Log.w(TAG, "PikaGlassActivity launch blocked immediately, attaching Presentation: " + actErr.getMessage());
                }
            }

            // 3. Direct DP Phone (without evapro.nebula) OR immediate BAL fallback: attach PikaGlassPresentation!
            if (PikaGlassPresentation.showOrUpdate(this, target, sp, forceBringToFront)) {
                mLastLaunchedDisplayId = extId;
                return;
            }

            // Last-resort Activity fallback if Presentation was rejected
            try {
                Intent gi = new Intent(this, PikaGlassActivity.class);
                if (sp != null && !sp.isEmpty()) {
                    gi.putExtra("common_service_params", sp);
                }
                gi.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                        | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                ActivityOptions opts = ActivityOptions.makeBasic();
                if (Build.VERSION.SDK_INT >= 26) {
                    opts.setLaunchDisplayId(extId);
                }
                startActivity(gi, opts.toBundle());
                mLastLaunchedDisplayId = extId;
            } catch (Throwable ignored) {
            }
        } catch (Throwable t) {
            Log.e(TAG, "ensureGlassActivityOnExternalDisplay failed", t);
            dismissPresentationCleanly();
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (PikaGamepad.handleKeyEvent(this, event)) {
            syncHighlightState();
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
    protected void onResume() {
        super.onResume();
        mResumed = true;
        if (mBuiltLang != PikaI18n.getLang(this)) {
            onLanguageSwitched();
        }
        syncPhoneGyroListenerForExternalGlasses();
        mHandler.removeCallbacks(mStatusUpdater);
        mHandler.post(mStatusUpdater);
        ensureGlassActivityOnExternalDisplay(false);
    }

    @Override
    protected void onPause() {
        mResumed = false;
        super.onPause();
        syncPhoneGyroListenerForExternalGlasses();
        mHandler.removeCallbacks(mStatusUpdater);
    }

    @Override
    protected void onDestroy() {
        mHandler.removeCallbacks(mBalFallbackCheck);
        dismissPresentationCleanly();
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
        if (!PikaGlassActivity.isShowingOnGlasses() && !PikaGlassPresentation.isShowingOnGlasses()) {
            PikaVoiceCommander.forceStop();
        }
        super.onDestroy();
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        if (event == null || event.sensor == null || !PikaNative.isLoaded()) return;
        if (PikaGamepad.isControllerMotionSensor(event.sensor)) return;
        if (PikaEntryActivity.hasExternalXrealDisplay(this)) return;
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
        syncPhoneGyroListenerForExternalGlasses();
        ensureGlassActivityOnExternalDisplay(false);
    }

    @Override
    public void onDisplayRemoved(int displayId) {
        PikaGlassPresentation.dismissIfOnDisplay(displayId);
        if (displayId == mLastLaunchedDisplayId) {
            mLastLaunchedDisplayId = -1;
        }
        syncPhoneGyroListenerForExternalGlasses();
    }

    @Override
    public void onDisplayChanged(int displayId) {
        PikaGlassPresentation.notifyDisplayChanged(displayId);
        ensureGlassActivityOnExternalDisplay(false);
    }
}
