package com.xreal.pikachuxr;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Point;
import android.hardware.display.DisplayManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Multi-Device & Multi-Glasses Entry Dispatcher for Pikachu Spatial Partner XR (com.xreal.pikachuxr).
 *
 * Compatible simultaneously with:
 *  1) Genuine XREAL Beam Pro (NebulaOS 2.0 / Android 14, model X4000 / product=eva) via TYPE_PRESENTATION
 *  2) Flagship Phones with ported NebulaOS (com.xreal.evapro.nebula, e.g. OnePlus 13 / SD 8 Elite / 8 Gen 3)
 *  3) Direct-DP Phones without Nebula or with legacy phone Nebula (e.g. Samsung Galaxy Z Flip6 / S-series)
 *  4) All XREAL Glasses: Air / Air 2 / Air 2 Pro / Air 2 Ultra + X1-equipped XREAL One / One Pro / 1S
 */
public class PikaEntryActivity extends Activity {
    private static final String TAG = "PikachuXR";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        PikaDiagnostics.installCrashGuard(this);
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
        boolean mirrorOnlyGlass = (extDisplayId <= 0) && isMirrorOnlyGlassHost(this);

        Log.i(TAG, "PikaEntryActivity onCreate: common_service_params="
                + (!serviceParams.isEmpty() ? "present(" + serviceParams.length() + ")" : "empty")
                + " forceMr=" + forceMr
                + " extDisplayId=" + extDisplayId
                + " beamPro=" + isGenuineXrealBeamProDevice()
                + " mirrorOnlyGlass=" + mirrorOnlyGlass);

        if (!serviceParams.isEmpty() || forceMr || extDisplayId > 0) {
            dispatchNativeMrDualDisplay(this, src, serviceParams);
        } else {
            Intent monoIntent = new Intent(this, MainActivity.class);
            if (src != null && src.getExtras() != null) {
                monoIntent.putExtras(src.getExtras());
            }
            if (mirrorOnlyGlass) {
                monoIntent.putExtra("mirror_glass_mode", true);
            }
            startActivity(monoIntent);
        }
        finish();
        overridePendingTransition(0, 0);
    }

    public static void dispatchNativeMrDualDisplay(Context ctx, Intent srcIntent, String serviceParams) {
        if (ctx == null) return;
        PikaDiagnostics.installCrashGuard(ctx);
        PikaNative.injectHexagonDspEnv(ctx);
        PikaNative.ensureLoaded(ctx);

        if (serviceParams != null && !serviceParams.isEmpty()) {
            PikaNative.setServiceParamsCached(serviceParams);
        }
        String cachedParams = PikaNative.getServiceParamsCached();
        int extDisplayId = findExternalXrealDisplayId(ctx);
        PikaDiagnostics.recordBreadcrumb("dispatchDualDisplay physExtId=" + extDisplayId
                + " beamPro=" + isGenuineXrealBeamProDevice()
                + " paramsLen=" + (cachedParams != null ? cachedParams.length() : 0));

        // Launch Phone Companion Controller on Display 0 using foreground Activity context (avoids Android 14+ BAL!).
        // PikaMrControlActivity then routes external rendering cleanly:
        //   - Genuine Beam Pro ("eva" / X4000): attaches PikaGlassPresentation (TYPE_PRESENTATION) without disturbing NRShadowActivity
        //   - Ported evapro.nebula Phone (OnePlus 13): launches opaque PikaGlassActivity on extDisplayId + 800ms Presentation fallback
        //   - Direct DP Phone: attaches PikaGlassPresentation with zero SYSTEM_ALERT_WINDOW needed
        PikaMrControlActivity.ensureVisibleOnPhoneDisplay(ctx, srcIntent, extDisplayId);
    }

    public static int getDisplayTypeSafe(Display d) {
        if (d == null) return -1;
        try {
            Method m = Display.class.getMethod("getType");
            Object v = m.invoke(d);
            if (v instanceof Integer) {
                return (Integer) v;
            }
        } catch (Throwable ignored) {
        }
        return -1;
    }

    public static boolean isGenuineXrealBeamProDevice() {
        String brand = (Build.BRAND != null) ? Build.BRAND.trim() : "";
        String mfg   = (Build.MANUFACTURER != null) ? Build.MANUFACTURER.trim() : "";
        String prod  = (Build.PRODUCT != null) ? Build.PRODUCT.trim() : "";
        String dev   = (Build.DEVICE != null) ? Build.DEVICE.trim() : "";
        String model = (Build.MODEL != null) ? Build.MODEL.trim() : "";
        if ("XREAL".equalsIgnoreCase(brand) || "NREAL".equalsIgnoreCase(brand)
                || "XREAL".equalsIgnoreCase(mfg) || "NREAL".equalsIgnoreCase(mfg)) {
            return true;
        }
        if ("eva".equalsIgnoreCase(prod) || "eva".equalsIgnoreCase(dev)) {
            return true;
        }
        String upperModel = model.toUpperCase(Locale.US);
        String upperProd  = prod.toUpperCase(Locale.US);
        String upperDev   = dev.toUpperCase(Locale.US);
        return upperModel.contains("X4000") || upperProd.contains("X4000") || upperDev.contains("X4000")
                || upperModel.contains("BEAM PRO");
    }

    public static Boolean isEvaRealDisplayConnected(Display d) {
        if (d == null) return null;
        try {
            Method m = d.getClass().getMethod("isRealDisplayConnected");
            m.setAccessible(true);
            Object v = m.invoke(d);
            if (v instanceof Boolean) {
                return (Boolean) v;
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    public static String getDisplayPnpIdSafe(Display d) {
        if (d == null || Build.VERSION.SDK_INT < 31) return "";
        try {
            Object info = Display.class.getMethod("getDeviceProductInfo").invoke(d);
            if (info != null) {
                Object pnp = info.getClass().getMethod("getManufacturerPnpId").invoke(info);
                Object pid = info.getClass().getMethod("getProductId").invoke(info);
                return (pnp != null ? pnp.toString() : "") + ":" + (pid != null ? pid.toString() : "");
            }
        } catch (Throwable ignored) {
        }
        return "";
    }

    /**
     * Strictly rejects NebulaOS offscreen sinks ("XREAL Virtual Display" 500x500 ImageReader,
     * LocalLaunchManager 2D AppProxy VirtualDisplays, screen recorders, and internal Display 0).
     */
    @SuppressWarnings("deprecation")
    public static boolean isVirtualOrNonPhysicalDisplay(Display d) {
        if (d == null || !d.isValid() || d.getDisplayId() == Display.DEFAULT_DISPLAY) {
            return true;
        }
        String rawName = d.getName();
        String name = (rawName != null) ? rawName.toLowerCase(Locale.US) : "";
        if (name.contains("virtual")
                || name.contains("imagereader")
                || name.contains("screencast")
                || name.contains("recording")
                || name.contains("overlay")
                || name.contains("miracast")
                || name.contains("wfd")
                || name.startsWith("xrbase")
                || name.contains("内置屏幕")
                || name.contains("built-in")) {
            return true;
        }
        // Display.TYPE_INTERNAL=1, TYPE_EXTERNAL=2, TYPE_WIFI=3, TYPE_OVERLAY=4, TYPE_VIRTUAL=5
        int type = getDisplayTypeSafe(d);
        if (type == 1 || type == 4 || type == 5) {
            return true;
        }
        // On genuine Beam Pro (X4000 / eva), XREAL's framework exposes Display.isRealDisplayConnected() for true DP/HDMI output!
        if (type != 2 /* TYPE_EXTERNAL */ && isGenuineXrealBeamProDevice()) {
            Boolean realConn = isEvaRealDisplayConnected(d);
            if (realConn != null && !realConn) {
                return true;
            }
        }
        int maxW = 0;
        int maxH = 0;
        try {
            Display.Mode cur = d.getMode();
            if (cur != null) {
                maxW = Math.max(maxW, Math.max(cur.getPhysicalWidth(), cur.getPhysicalHeight()));
                maxH = Math.max(maxH, Math.min(cur.getPhysicalWidth(), cur.getPhysicalHeight()));
            }
            Display.Mode[] modes = d.getSupportedModes();
            if (modes != null) {
                for (Display.Mode m : modes) {
                    if (m == null) continue;
                    maxW = Math.max(maxW, Math.max(m.getPhysicalWidth(), m.getPhysicalHeight()));
                    maxH = Math.max(maxH, Math.min(m.getPhysicalWidth(), m.getPhysicalHeight()));
                }
            }
            if (maxW == 0) {
                Point pt = new Point();
                d.getRealSize(pt);
                maxW = Math.max(pt.x, pt.y);
                maxH = Math.min(pt.x, pt.y);
            }
        } catch (Throwable ignored) {
        }
        return (maxW < 1280 || maxH < 720);
    }

    public static Display findPhysicalExternalDisplay(Context ctx) {
        if (ctx == null) return null;
        try {
            DisplayManager dm = (DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);
            if (dm == null) return null;

            List<Display> candidates = new ArrayList<>();
            Display[] pres = dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
            if (pres != null) {
                for (Display d : pres) {
                    if (d != null) candidates.add(d);
                }
            }
            Display[] all = dm.getDisplays();
            if (all != null) {
                for (Display d : all) {
                    if (d == null) continue;
                    boolean exists = false;
                    for (Display ex : candidates) {
                        if (ex.getDisplayId() == d.getDisplayId()) {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) candidates.add(d);
                }
            }

            Display best = null;
            int bestScore = Integer.MIN_VALUE;
            for (Display d : candidates) {
                if (isVirtualOrNonPhysicalDisplay(d)) continue;

                int score = 0;
                int type = getDisplayTypeSafe(d);
                if (type == 2 /* TYPE_EXTERNAL */) score += 300;
                if ((d.getFlags() & Display.FLAG_PRESENTATION) != 0) score += 150;

                String pnp = getDisplayPnpIdSafe(d);
                if (pnp.startsWith("MRG:") || pnp.startsWith("NRL:")) {
                    score += 1000; // Verified XREAL / Nreal optical EDID (Light, Air, Air 2, Air 2 Pro, Air 2 Ultra, One)!
                }
                if (isGenuineXrealBeamProDevice() && Boolean.TRUE.equals(isEvaRealDisplayConnected(d))) {
                    score += 600;
                }

                Display.Mode cur = d.getMode();
                if (cur != null) {
                    int cw = Math.max(cur.getPhysicalWidth(), cur.getPhysicalHeight());
                    if (cw >= 3840) score += 400;
                    else if (cw >= 1920) score += 180;
                }
                Display.Mode[] modes = d.getSupportedModes();
                if (modes != null) {
                    for (Display.Mode m : modes) {
                        if (m != null && Math.max(m.getPhysicalWidth(), m.getPhysicalHeight()) >= 3840) {
                            score += 250;
                            break;
                        }
                    }
                }
                String name = (d.getName() != null) ? d.getName().toLowerCase(Locale.US) : "";
                if (name.contains("hdmi") || name.contains("dp") || name.contains("xreal") || name.contains("nreal")) {
                    score += 80;
                }

                if (score > bestScore) {
                    bestScore = score;
                    best = d;
                }
            }
            return best;
        } catch (Throwable t) {
            Log.w(TAG, "findPhysicalExternalDisplay notice: " + t.getMessage());
        }
        return null;
    }

    public static Display findBestExternalXrealDisplay(Context ctx) {
        return findPhysicalExternalDisplay(ctx);
    }

    public static int findExternalXrealDisplayId(Context ctx) {
        Display d = findPhysicalExternalDisplay(ctx);
        return (d != null) ? d.getDisplayId() : -1;
    }

    public static boolean hasExternalXrealDisplay(Context ctx) {
        return findPhysicalExternalDisplay(ctx) != null;
    }

    public static boolean isXrealUsbConnected(Context ctx) {
        if (ctx == null) return false;
        try {
            UsbManager um = (UsbManager) ctx.getSystemService(Context.USB_SERVICE);
            if (um == null) return false;
            Map<String, UsbDevice> map = um.getDeviceList();
            if (map == null || map.isEmpty()) return false;
            for (UsbDevice d : map.values()) {
                if (d == null) continue;
                int vid = d.getVendorId();
                if (vid == 0x3318 || (vid == 0x5343 && d.getProductId() == 0x0200) || vid == 0x05A9) {
                    return true;
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    /**
     * Detects mirror-only DP phones (e.g. Samsung Galaxy Z Flip6 without DeX secondary display)
     * where XREAL USB hardware (VID=0x3318) is connected, yet Android exposes no secondary physical display.
     */
    public static boolean isMirrorOnlyGlassHost(Context ctx) {
        if (ctx == null) return false;
        return isXrealUsbConnected(ctx) && (findPhysicalExternalDisplay(ctx) == null);
    }
}
