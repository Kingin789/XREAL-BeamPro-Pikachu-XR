package com.xreal.pikachuxr;

import android.app.Activity;
import android.app.ActivityOptions;
import android.content.Context;
import android.content.Intent;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;

/**
 * Entry Dispatcher Activity for Pikachu Spatial Partner XR (com.xreal.pikachuxr).
 * Launches synchronously on both XREAL Glasses (3840x1080 @ 72Hz) and Phone Display 0.
 */
public class PikaEntryActivity extends Activity {
    private static final String TAG = "PikachuXR";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        PikaNative.injectHexagonDspEnv(this);
        PikaNative.ensureLoaded(this);

        super.onCreate(savedInstanceState);

        Intent src = getIntent();
        String serviceParams = PikaNative.extractServiceParamsFromIntent(src);
        if (serviceParams.isEmpty() && src != null && Intent.ACTION_MAIN.equals(src.getAction())) {
            PikaNative.setServiceParamsCached("");
        }
        boolean forceMr = (src != null) && src.getBooleanExtra("force_mr_mode", false);
        int extDisplayId = findExternalXrealDisplayId(this);

        Log.i(TAG, "PikaEntryActivity onCreate: common_service_params="
                + (!serviceParams.isEmpty() ? serviceParams : "empty")
                + " forceMr=" + forceMr
                + " extDisplayId=" + extDisplayId);

        if (!serviceParams.isEmpty() || forceMr || extDisplayId > 0) {
            dispatchNativeMrDualDisplay(this, src, serviceParams);
        } else {
            Intent monoIntent = new Intent(this, MainActivity.class);
            if (src != null && src.getExtras() != null) {
                monoIntent.putExtras(src.getExtras());
            }
            startActivity(monoIntent);
        }
        finish();
        overridePendingTransition(0, 0);
    }

    public static void dispatchNativeMrDualDisplay(Context ctx, Intent srcIntent, String serviceParams) {
        if (ctx == null) return;
        PikaNative.injectHexagonDspEnv(ctx);
        PikaNative.ensureLoaded(ctx);

        if (serviceParams != null && !serviceParams.isEmpty()) {
            PikaNative.setServiceParamsCached(serviceParams);
        }
        String cachedParams = PikaNative.getServiceParamsCached();
        int extDisplayId = findExternalXrealDisplayId(ctx);
        Context appCtx = ctx.getApplicationContext();

        // 1. Launch Phone 24-Action Companion Controller on Display 0 FIRST
        PikaMrControlActivity.ensureVisibleOnPhoneDisplay(appCtx, extDisplayId);

        // 2. Launch Full-FOV 3840x1080 @ 72Hz Stereo Bare-Hand MR Activity on XREAL Glasses Display SECOND
        if (extDisplayId > 0) {
            try {
                Intent gi = new Intent(appCtx, PikaGlassActivity.class);
                if (srcIntent != null && srcIntent.getExtras() != null) {
                    gi.putExtras(srcIntent.getExtras());
                }
                if (cachedParams != null && !cachedParams.isEmpty()) {
                    gi.putExtra("common_service_params", cachedParams);
                }
                gi.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                        | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                if (Build.VERSION.SDK_INT >= 26) {
                    ActivityOptions opts = ActivityOptions.makeBasic();
                    opts.setLaunchDisplayId(extDisplayId);
                    appCtx.startActivity(gi, opts.toBundle());
                } else {
                    appCtx.startActivity(gi);
                }
            } catch (Throwable t) {
                Log.w(TAG, "dispatchNativeMrDualDisplay glass launch notice: " + t.getMessage());
            }
        }
    }

    public static int findExternalXrealDisplayId(Context ctx) {
        if (ctx == null) return -1;
        try {
            DisplayManager dm = (DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);
            if (dm == null) return -1;
            int fallbackExtId = -1;
            for (Display d : dm.getDisplays()) {
                if (d == null || !d.isValid() || d.getDisplayId() == Display.DEFAULT_DISPLAY) continue;
                Display.Mode m = d.getMode();
                String name = (d.getName() != null) ? d.getName().toLowerCase() : "";
                int pw = (m != null) ? m.getPhysicalWidth() : 0;
                int ph = (m != null) ? m.getPhysicalHeight() : 0;
                if (pw >= 3840 || ph >= 3840 || name.contains("xreal") || name.contains("nreal")) {
                    return d.getDisplayId();
                }
                if (fallbackExtId < 0 && (pw >= 1920 || ph >= 1080)) {
                    fallbackExtId = d.getDisplayId();
                }
            }
            return fallbackExtId;
        } catch (Throwable ignored) {
        }
        return -1;
    }

    public static boolean hasExternalXrealDisplay(Context ctx) {
        return findExternalXrealDisplayId(ctx) > 0;
    }
}
