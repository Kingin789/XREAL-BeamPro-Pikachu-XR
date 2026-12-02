package com.xreal.pikachuxr;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.ApplicationExitInfo;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.hardware.display.DisplayManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.system.Os;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.xreal.sparrow.util.ServerNameHelper;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Zero-ADB 1-Click Diagnostic Report Collector & Crash Breadcrumb Recorder.
 *
 * Collects SoC/RAM, all Displays (PnP EDID, modes, virtual-filter status), USB VID/PID & permissions,
 * installed Nebula packages, Hexagon DSP env, Gamepad/Sensor isolation status, Native C++ 6DoF/GL/Hand
 * snapshot, ApplicationExitInfo historical exits, and current-PID logcat tail -> copies to Clipboard,
 * saves to external private storage, and opens an instant scrollable dialog.
 */
public final class PikaDiagnostics {
    private static final String TAG = "PikachuXR";
    private static final String CRASH_FILE_NAME = "pikachuxr_last_crash.txt";
    private static final String LATEST_DIAG_FILE = "pikachuxr_diag_latest.txt";
    private static final int MAX_BREADCRUMBS = 48;

    private static final ArrayDeque<String> sBreadcrumbs = new ArrayDeque<>();
    private static volatile boolean sCrashGuardInstalled = false;

    private PikaDiagnostics() {}

    public static synchronized void installCrashGuard(Context ctx) {
        if (sCrashGuardInstalled || ctx == null) return;
        sCrashGuardInstalled = true;
        final Context appCtx = (ctx.getApplicationContext() != null) ? ctx.getApplicationContext() : ctx;
        final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, throwable) -> {
            try {
                StringWriter sw = new StringWriter();
                PrintWriter pw = new PrintWriter(sw);
                String ts = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS", Locale.US).format(new Date());
                pw.println("CrashTime: " + ts + " | Thread: " + (thread != null ? thread.getName() : "null"));
                if (throwable != null) {
                    throwable.printStackTrace(pw);
                }
                pw.flush();
                File dir = appCtx.getExternalFilesDir(null);
                if (dir == null) dir = appCtx.getFilesDir();
                File crashFile = new File(dir, CRASH_FILE_NAME);
                try (FileOutputStream fos = new FileOutputStream(crashFile, false)) {
                    fos.write(sw.toString().getBytes(StandardCharsets.UTF_8));
                }
            } catch (Throwable ignored) {
            }
            if (prev != null) {
                prev.uncaughtException(thread, throwable);
            }
        });
    }

    public static synchronized void recordBreadcrumb(String msg) {
        if (msg == null) return;
        String ts = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
        if (sBreadcrumbs.size() >= MAX_BREADCRUMBS) {
            sBreadcrumbs.pollFirst();
        }
        sBreadcrumbs.addLast("[" + ts + "] " + msg);
    }

    public static void copyAndShowDialog(final Activity activity) {
        if (activity == null || activity.isFinishing()) return;
        final String logcatTail = readCurrentPidLogcatTail(200);
        final String errSummary = buildErrorHighlights(activity, logcatTail);
        final String report = buildFullDiagnosticReportWithLogcat(activity, errSummary, logcatTail);
        File savedFile = saveReportToFile(activity, report);
        boolean copied = copyToClipboard(activity, report);

        final int lang = PikaI18n.getLang(activity);
        String toastMsg = PikaI18n.diagCopiedToast(lang, copied)
                + (savedFile != null ? ("\n" + savedFile.getAbsolutePath()) : "");
        Toast.makeText(activity, toastMsg, Toast.LENGTH_LONG).show();

        try {
            ScrollView sv = new ScrollView(activity);
            int pad = Math.round(12 * activity.getResources().getDisplayMetrics().density);
            TextView tv = new TextView(activity);
            tv.setText(report);
            tv.setTextColor(Color.parseColor("#E8F6FF"));
            tv.setBackgroundColor(Color.parseColor("#100D18"));
            tv.setTypeface(Typeface.MONOSPACE);
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
            tv.setPadding(pad, pad, pad, pad);
            tv.setTextIsSelectable(true);
            sv.addView(tv);

            new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(PikaI18n.diagDialogTitle(lang))
                    .setView(sv)
                    .setPositiveButton(PikaI18n.diagCopyFullBtn(lang), (d, w) -> {
                        copyToClipboard(activity, report);
                        Toast.makeText(activity, PikaI18n.diagCopiedToast(lang, true), Toast.LENGTH_SHORT).show();
                    })
                    .setNeutralButton(PikaI18n.diagCopyErrBtn(lang), (d, w) -> {
                        copyToClipboard(activity, errSummary);
                        Toast.makeText(activity, PikaI18n.diagCopiedToast(lang, true), Toast.LENGTH_SHORT).show();
                    })
                    .setNegativeButton(PikaI18n.closeLabel(lang), null)
                    .show();
        } catch (Throwable t) {
            Log.w(TAG, "Show diagnostic dialog notice: " + t.getMessage());
        }
    }

    private static String buildErrorHighlights(Context ctx, String logcatTail) {
        StringBuilder err = new StringBuilder(1024);
        err.append("[0] 报错与异常摘要 (Error & Warning Highlights)\n");
        int hitCount = 0;

        if (!PikaNative.isLoaded()) {
            err.append("  [FATAL] libpikachu_mr.so 未加载成功！\n");
            hitCount++;
        }
        if (ctx != null) {
            try {
                File dir = ctx.getExternalFilesDir(null);
                if (dir == null) dir = ctx.getFilesDir();
                File cf = new File(dir, CRASH_FILE_NAME);
                if (cf.isFile() && cf.length() > 0) {
                    err.append("  [CRASH] 捕获到上次未处理崩溃堆栈 (").append(cf.getName()).append("):\n");
                    byte[] cb = new byte[(int) Math.min(cf.length(), 1400)];
                    try (FileInputStream fis = new FileInputStream(cf)) {
                        int n = fis.read(cb);
                        if (n > 0) err.append(new String(cb, 0, n, StandardCharsets.UTF_8)).append('\n');
                    }
                    hitCount++;
                }
            } catch (Throwable ignored) {
            }

            if (Build.VERSION.SDK_INT >= 30) {
                try {
                    ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
                    if (am != null) {
                        List<ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(ctx.getPackageName(), 0, 4);
                        if (exits != null) {
                            for (ApplicationExitInfo e : exits) {
                                int r = e.getReason();
                                if (r == ApplicationExitInfo.REASON_CRASH
                                        || r == ApplicationExitInfo.REASON_CRASH_NATIVE
                                        || r == ApplicationExitInfo.REASON_ANR
                                        || r == ApplicationExitInfo.REASON_LOW_MEMORY
                                        || r == ApplicationExitInfo.REASON_INITIALIZATION_FAILURE) {
                                    err.append("  [HIST_EXIT] reason=").append(r)
                                       .append(" status=").append(e.getStatus())
                                       .append(" desc=\"").append(e.getDescription()).append("\"\n");
                                    hitCount++;
                                }
                            }
                        }
                    }
                } catch (Throwable ignored) {
                }
            }
        }

        if (logcatTail != null && !logcatTail.isEmpty()) {
            String[] lines = logcatTail.split("\n");
            int logErrShown = 0;
            for (int i = lines.length - 1; i >= 0 && logErrShown < 24; i--) {
                String ln = lines[i];
                if (ln.contains(" E/") || ln.contains(" F/")
                        || ln.contains(" E ") || ln.contains(" F ")
                        || ln.contains("Exception") || ln.contains("Error")
                        || ln.contains("FATAL") || ln.contains("failed")
                        || ln.contains("rc=-")) {
                    err.append("  [LOG] ").append(ln.trim()).append('\n');
                    hitCount++;
                    logErrShown++;
                }
            }
        }

        if (hitCount == 0) {
            err.append("  ✅ 当前未检测到崩溃或错误日志（以下附完整设备/眼镜/6DoF运行诊断参数）\n");
        }
        return err.toString();
    }

    private static boolean copyToClipboard(Context ctx, String text) {
        try {
            ClipboardManager cm = (ClipboardManager) ctx.getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("PikachuXR_Diagnostics", text));
                return true;
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    private static File saveReportToFile(Context ctx, String text) {
        try {
            File dir = ctx.getExternalFilesDir(null);
            if (dir == null) dir = ctx.getFilesDir();
            if (!dir.exists()) dir.mkdirs();
            File f = new File(dir, LATEST_DIAG_FILE);
            try (FileOutputStream fos = new FileOutputStream(f, false)) {
                fos.write(text.getBytes(StandardCharsets.UTF_8));
            }
            return f;
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static String buildFullDiagnosticReport(Context ctx) {
        String tail = readCurrentPidLogcatTail(200);
        return buildFullDiagnosticReportWithLogcat(ctx, buildErrorHighlights(ctx, tail), tail);
    }

    @SuppressWarnings("deprecation")
    private static String buildFullDiagnosticReportWithLogcat(Context ctx, String errSummary, String logcatTail) {
        StringBuilder sb = new StringBuilder(10240);
        String nowStr = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS Z", Locale.US).format(new Date());
        sb.append("=== Pikachu Spatial Partner XR Diagnostic Report ===\n");
        sb.append("Time: ").append(nowStr).append('\n');
        sb.append("PID: ").append(android.os.Process.myPid())
          .append(" | Pkg: ").append(ctx != null ? ctx.getPackageName() : "null").append("\n\n");

        if (errSummary != null && !errSummary.isEmpty()) {
            sb.append(errSummary);
        }

        // 1. Device / SoC / Memory / Compatibility Flags
        sb.append("\n[1] Host Device & SoC\n");
        sb.append("  Brand/Mfg/Model: ").append(Build.BRAND).append(" / ")
          .append(Build.MANUFACTURER).append(" / ").append(Build.MODEL).append('\n');
        sb.append("  Product/Device/Board/HW: ").append(Build.PRODUCT).append(" / ")
          .append(Build.DEVICE).append(" / ").append(Build.BOARD).append(" / ").append(Build.HARDWARE).append('\n');
        if (Build.VERSION.SDK_INT >= 31) {
            sb.append("  SoC: ").append(Build.SOC_MANUFACTURER).append(" ").append(Build.SOC_MODEL).append('\n');
        }
        sb.append("  Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        try {
            long pageSz = Os.sysconf(android.system.OsConstants._SC_PAGESIZE);
            sb.append("  KernelPageSize: ").append(pageSz).append(" bytes\n");
        } catch (Throwable ignored) {
        }
        if (ctx != null) {
            try {
                ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
                if (am != null) {
                    ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
                    am.getMemoryInfo(mi);
                    sb.append("  RAM: avail=").append(mi.availMem / (1024 * 1024))
                      .append("MB / total=").append(mi.totalMem / (1024 * 1024))
                      .append("MB (lowMem=").append(mi.lowMemory).append(")\n");
                }
            } catch (Throwable ignored) {
            }
            sb.append("  Flags: genuineBeamPro=").append(PikaEntryActivity.isGenuineXrealBeamProDevice())
              .append(" | mirrorOnlyHost=").append(PikaEntryActivity.isMirrorOnlyGlassHost(ctx))
              .append(" | x1Bypass=").append(PikaNative.isXrealOneLegacyBypassActive())
              .append(" | renderMode=").append(PikaNative.getDisplayRenderMode(ctx))
              .append(" | glassActShowing=").append(PikaGlassActivity.isShowingOnGlasses())
              .append(" | presShowing=").append(PikaGlassPresentation.isShowingOnGlasses())
              .append(" (disp=").append(PikaGlassPresentation.getActiveDisplayId()).append(")\n");
        }

        // 2. DisplayManager Physical & Virtual Displays
        sb.append("\n[2] Displays\n");
        if (ctx != null) {
            try {
                Display bestExt = PikaEntryActivity.findPhysicalExternalDisplay(ctx);
                sb.append("  SelectedBestExternalId: ").append(bestExt != null ? bestExt.getDisplayId() : -1).append('\n');
                DisplayManager dm = (DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);
                Display[] all = (dm != null) ? dm.getDisplays() : null;
                if (all != null) {
                    for (Display d : all) {
                        if (d == null) continue;
                        Display.Mode cur = d.getMode();
                        sb.append("  Display[").append(d.getDisplayId()).append("] name=\"").append(d.getName()).append("\"")
                          .append(" type=").append(PikaEntryActivity.getDisplayTypeSafe(d))
                          .append(" flags=0x").append(Integer.toHexString(d.getFlags()))
                          .append(" pnp=\"").append(PikaEntryActivity.getDisplayPnpIdSafe(d)).append("\"")
                          .append(" evaReal=").append(PikaEntryActivity.isEvaRealDisplayConnected(d))
                          .append(" filteredVirtual=").append(PikaEntryActivity.isVirtualOrNonPhysicalDisplay(d))
                          .append(" has72Hz=").append(PikaGlassPresentation.displaySupports72Hz(d));
                        if (cur != null) {
                            sb.append(" cur=").append(cur.getPhysicalWidth()).append("x")
                              .append(cur.getPhysicalHeight()).append("@")
                              .append(String.format(Locale.US, "%.1fHz", cur.getRefreshRate()));
                        }
                        sb.append("\n    modes: ");
                        Display.Mode[] ms = d.getSupportedModes();
                        if (ms != null) {
                            for (int i = 0; i < ms.length; i++) {
                                Display.Mode m = ms[i];
                                if (m == null) continue;
                                if (i > 0) sb.append(", ");
                                sb.append('[').append(m.getModeId()).append(']')
                                  .append(m.getPhysicalWidth()).append('x').append(m.getPhysicalHeight())
                                  .append('@').append(Math.round(m.getRefreshRate()));
                            }
                        }
                        sb.append('\n');
                    }
                }
            } catch (Throwable t) {
                sb.append("  DisplayError: ").append(t.getMessage()).append('\n');
            }
        }

        // 3. USB Devices & Permissions
        sb.append("\n[3] USB Devices\n");
        if (ctx != null) {
            try {
                UsbManager um = (UsbManager) ctx.getSystemService(Context.USB_SERVICE);
                Map<String, UsbDevice> map = (um != null) ? um.getDeviceList() : null;
                if (map == null || map.isEmpty()) {
                    sb.append("  (no USB devices visible to UsbManager)\n");
                } else {
                    for (UsbDevice ud : map.values()) {
                        if (ud == null) continue;
                        sb.append(String.format(Locale.US,
                                "  USB %s vid=0x%04x pid=0x%04x prod=\"%s\" mfg=\"%s\" perm=%s x1=%s ifaces=",
                                ud.getDeviceName(), ud.getVendorId(), ud.getProductId(),
                                ud.getProductName(), ud.getManufacturerName(),
                                um.hasPermission(ud), PikaNative.isUsbDeviceXrealOneSeries(ud)));
                        for (int i = 0; i < ud.getInterfaceCount(); i++) {
                            UsbInterface uif = ud.getInterface(i);
                            if (i > 0) sb.append(',');
                            sb.append(uif.getId()).append(":c").append(uif.getInterfaceClass());
                        }
                        sb.append('\n');
                    }
                }
            } catch (Throwable t) {
                sb.append("  UsbError: ").append(t.getMessage()).append('\n');
            }
        }

        // 4. Installed XREAL / Nebula Packages & Hexagon DSP Paths
        sb.append("\n[4] Installed XR Packages & DSP Env\n");
        if (ctx != null) {
            sb.append("  ActiveNrServerPkg: ").append(ServerNameHelper.resolveInstalledNrServerPackage(ctx)).append('\n');
            String[] pkgs = new String[]{
                    "dev.spacedesk.next",
                    "com.universal.xrbase",
                    "com.xreal.evapro.nebula",
                    "com.xreal.evapro.store",
                    "ai.nreal.evapro.nebula",
                    "ai.nreal.nebula.universal",
                    "ai.nreal.nebula.mainland",
                    "com.nreal.glasses",
                    "com.xreal.companion"
            };
            PackageManager pm = ctx.getPackageManager();
            for (String p : pkgs) {
                try {
                    PackageInfo pi = pm.getPackageInfo(p, 0);
                    ApplicationInfo ai = pi.applicationInfo;
                    long vc = (Build.VERSION.SDK_INT >= 28) ? pi.getLongVersionCode() : pi.versionCode;
                    sb.append("  [INSTALLED] ").append(p).append(" v=").append(pi.versionName)
                      .append(" (").append(vc).append(") lib=")
                      .append(ai != null ? ai.nativeLibraryDir : "null").append('\n');
                } catch (Throwable ignored) {
                }
            }
        }
        sb.append("  ADSP_LIBRARY_PATH=").append(Os.getenv("ADSP_LIBRARY_PATH")).append('\n');

        // 5. Gamepad & Motion Sensor Isolation
        sb.append("\n[5] Gamepads & Sensor Filter\n");
        sb.append(PikaGamepad.getDiagnosticSummary(ctx));

        // 6. Native C++ Engine & NRSDK Status
        sb.append("\n[6] Native C++ Engine & NRSDK\n");
        if (PikaNative.isLoaded()) {
            try {
                sb.append(PikaNative.nativeGetDiagnosticSummary()).append('\n');
            } catch (Throwable t) {
                sb.append("  nativeGetDiagnosticSummary error: ").append(t.getMessage()).append('\n');
            }
        } else {
            sb.append("  libpikachu_mr.so NOT loaded!\n");
        }

        // 7. Breadcrumbs, Persisted Crash & Historical ApplicationExitInfo
        sb.append("\n[7] Breadcrumbs & Historical Exits\n");
        synchronized (PikaDiagnostics.class) {
            for (String bc : sBreadcrumbs) {
                sb.append("  ").append(bc).append('\n');
            }
        }
        if (ctx != null) {
            try {
                File dir = ctx.getExternalFilesDir(null);
                if (dir == null) dir = ctx.getFilesDir();
                File cf = new File(dir, CRASH_FILE_NAME);
                if (cf.isFile() && cf.length() > 0) {
                    sb.append("  --- Last Persisted Java Crash ---\n");
                    byte[] cb = new byte[(int) Math.min(cf.length(), 2048)];
                    try (FileInputStream fis = new FileInputStream(cf)) {
                        int n = fis.read(cb);
                        if (n > 0) sb.append(new String(cb, 0, n, StandardCharsets.UTF_8)).append('\n');
                    }
                }
            } catch (Throwable ignored) {
            }
            if (Build.VERSION.SDK_INT >= 30) {
                try {
                    ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
                    if (am != null) {
                        List<ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(ctx.getPackageName(), 0, 5);
                        if (exits != null) {
                            for (ApplicationExitInfo e : exits) {
                                sb.append("  ExitInfo: reason=").append(e.getReason())
                                  .append(" status=").append(e.getStatus())
                                  .append(" pss=").append(e.getPss()).append("KB")
                                  .append(" desc=\"").append(e.getDescription()).append("\"\n");
                            }
                        }
                    }
                } catch (Throwable ignored) {
                }
            }
        }

        // 8. Current-PID Logcat Tail
        sb.append("\n[8] Current Process Logcat Tail\n");
        sb.append(logcatTail != null ? logcatTail : readCurrentPidLogcatTail(180));
        return sb.toString();
    }

    public static String readCurrentPidLogcatTail(int maxLines) {
        StringBuilder out = new StringBuilder();
        Process proc = null;
        try {
            int pid = android.os.Process.myPid();
            proc = new ProcessBuilder("logcat", "-d", "-v", "time", "--pid=" + pid, "-t", String.valueOf(maxLines))
                    .redirectErrorStream(true)
                    .start();
            try (BufferedReader br = new BufferedReader(
                    new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    out.append("  ").append(line).append('\n');
                }
            }
        } catch (Throwable t) {
            out.append("  (logcat capture notice: ").append(t.getMessage()).append(")\n");
        } finally {
            if (proc != null) {
                try { proc.destroy(); } catch (Throwable ignored) {}
            }
        }
        return out.toString();
    }
}
