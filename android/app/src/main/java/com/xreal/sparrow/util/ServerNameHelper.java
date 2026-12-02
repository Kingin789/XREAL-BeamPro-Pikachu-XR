package com.xreal.sparrow.util;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;

import java.io.File;
import java.util.List;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;

/**
 * Android 14/15/16 + EvaPro Nebula ("我的眼镜") ServerNameHelper bridge for NRSDK 2.4 / 3.1.
 * Resolves "com.xreal.evapro.nebula" Acceptor & SparrowLoader services immediately so
 * XREAL Air 2 Ultra 6DoF SLAM and 21-Joint Bare-Hand Tracking bind cleanly without USB contention.
 */
public class ServerNameHelper {
    public static final String CLIENT_RECEIVER_ID = "ai.nreal.sparrow.util.action.ClientReceiver";
    public static final String CLIENT_RECEIVER_MSGNAME = "clientName";
    public static final int CLIENT_TRY_TIMES = 5;
    public static final int CLIENT_WAIT_SECONDS = 1;
    public static final String SERVER_RECEIVER_ID = "ai.nreal.sparrow.util.action.ServiceReceiver";
    public static final String SERVER_RECEIVER_MSGNAME = "serverName";

    private static final String TAG = "StarHandXR";
    private static volatile String service_package_name = "";
    private static HandlerThread serverNameThread = null;
    private static ServiceReceiver mServiceReceiver = null;

    public static class ClientReceiver extends BroadcastReceiver {
        private final Semaphore mSemaphore;

        public ClientReceiver(Semaphore sem) {
            this.mSemaphore = sem;
        }

        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent != null) {
                Bundle extras = intent.getExtras();
                if (extras != null) {
                    Object val = extras.get(SERVER_RECEIVER_MSGNAME);
                    if (val != null) {
                        String s = val.toString();
                        if (!s.isEmpty()) {
                            service_package_name = s;
                        }
                    }
                }
            }
            if (mSemaphore != null) {
                mSemaphore.release();
            }
        }
    }

    public static class ServiceReceiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (context == null) return;
            Intent reply = new Intent(CLIENT_RECEIVER_ID);
            reply.putExtra(SERVER_RECEIVER_MSGNAME, context.getPackageName());
            if (intent != null && intent.getExtras() != null) {
                Object client = intent.getExtras().get(CLIENT_RECEIVER_MSGNAME);
                if (client != null && !client.toString().isEmpty()) {
                    reply.setPackage(client.toString());
                }
            }
            reply.addFlags(Intent.FLAG_INCLUDE_STOPPED_PACKAGES | Intent.FLAG_RECEIVER_FOREGROUND);
            context.sendBroadcast(reply);
        }
    }

    private static boolean hasBundledNrApi(ApplicationInfo ai) {
        if (ai == null) return false;
        try {
            if (ai.nativeLibraryDir != null && !ai.nativeLibraryDir.isEmpty()
                    && new File(ai.nativeLibraryDir, "libnr_api.so").exists()) {
                return true;
            }
            if (ai.sourceDir != null && !ai.sourceDir.isEmpty()) {
                File parent = new File(ai.sourceDir).getParentFile();
                if (parent != null && new File(parent, "lib/arm64/libnr_api.so").exists()) {
                    return true;
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    public static String resolveInstalledNrServerPackage(Context ctx) {
        if (ctx == null) return "com.xreal.evapro.nebula";
        PackageManager pm = ctx.getPackageManager();
        if (pm != null) {
            try {
                ApplicationInfo sd = pm.getApplicationInfo("dev.spacedesk.next", 0);
                if (hasBundledNrApi(sd)) return "dev.spacedesk.next";
            } catch (Throwable ignored) {
            }
            try {
                Intent svcIntent = new Intent("ai.nreal.nrsdk.network.type.server");
                List<ResolveInfo> list = pm.queryIntentServices(svcIntent, 0);
                if (list != null) {
                    for (ResolveInfo ri : list) {
                        if (ri != null && ri.serviceInfo != null && ri.serviceInfo.packageName != null
                                && !ri.serviceInfo.packageName.isEmpty()) {
                            return ri.serviceInfo.packageName;
                        }
                    }
                }
            } catch (Throwable ignored) {
            }

            String[] candidates = new String[]{
                    "com.universal.xrbase",
                    "com.xreal.evapro.nebula",
                    "ai.nreal.evapro.nebula",
                    "ai.nreal.nebula.universal",
                    "ai.nreal.nebula.mainland",
                    "com.xreal.companion",
                    "com.nreal.glasses"
            };
            for (String pkg : candidates) {
                try {
                    ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
                    if (ai != null) return pkg;
                } catch (Throwable ignored) {
                }
            }
        }

        String[] privApks = new String[]{
                "/system/priv-app/Nebula/Nebula.apk",
                "/product/priv-app/Nebula/Nebula.apk",
                "/system_ext/priv-app/Nebula/Nebula.apk",
                "/vendor/priv-app/Nebula/Nebula.apk"
        };
        for (String p : privApks) {
            try {
                if (new File(p).exists()) {
                    return "com.xreal.evapro.nebula";
                }
            } catch (Throwable ignored) {
            }
        }
        return "";
    }

    public static String GetServerName(Context context) {
        if (service_package_name != null && !service_package_name.isEmpty()) {
            return service_package_name;
        }
        String resolvedPkg = resolveInstalledNrServerPackage(context);
        if (context != null) {
            HandlerThread ht = new HandlerThread("StarHandSvrName");
            ht.start();
            Handler handler = new Handler(ht.getLooper());
            Semaphore sem = new Semaphore(0);
            ClientReceiver receiver = new ClientReceiver(sem);
            boolean registered = false;
            try {
                IntentFilter filter = new IntentFilter(CLIENT_RECEIVER_ID);
                if (Build.VERSION.SDK_INT > 32) {
                    context.registerReceiver(receiver, filter, null, handler, 2 /* RECEIVER_EXPORTED */);
                } else {
                    context.registerReceiver(receiver, filter, null, handler);
                }
                registered = true;

                final String targetPkg = resolvedPkg;
                handler.post(() -> {
                    try {
                        if (targetPkg != null && !targetPkg.isEmpty()) {
                            Intent explicitReq = new Intent(SERVER_RECEIVER_ID);
                            explicitReq.setPackage(targetPkg);
                            explicitReq.putExtra(CLIENT_RECEIVER_MSGNAME, context.getPackageName());
                            explicitReq.addFlags(Intent.FLAG_INCLUDE_STOPPED_PACKAGES | Intent.FLAG_RECEIVER_FOREGROUND);
                            context.sendBroadcast(explicitReq);
                        }
                        Intent implicitReq = new Intent(SERVER_RECEIVER_ID);
                        implicitReq.putExtra(CLIENT_RECEIVER_MSGNAME, context.getPackageName());
                        implicitReq.addFlags(Intent.FLAG_RECEIVER_FOREGROUND);
                        context.sendBroadcast(implicitReq);
                    } catch (Throwable ignored) {
                    }
                });

                sem.tryAcquire(150, TimeUnit.MILLISECONDS);
            } catch (Throwable t) {
                Log.w(TAG, "ServerNameHelper broadcast probe notice: " + t.getMessage());
            } finally {
                if (registered) {
                    try { context.unregisterReceiver(receiver); } catch (Throwable ignored) {}
                }
                try { ht.quitSafely(); } catch (Throwable ignored) {}
            }
        }

        if ((service_package_name == null || service_package_name.isEmpty())
                && resolvedPkg != null && !resolvedPkg.isEmpty()) {
            service_package_name = resolvedPkg;
        }
        Log.i(TAG, "ServerNameHelper.GetServerName -> " + service_package_name);
        return service_package_name != null ? service_package_name : "";
    }

    public static synchronized void StartReceiver(Context context) {
        if (context == null || mServiceReceiver != null) return;
        try {
            if (serverNameThread == null) {
                serverNameThread = new HandlerThread("StarHandNRSvr");
                serverNameThread.start();
            }
            mServiceReceiver = new ServiceReceiver();
            IntentFilter filter = new IntentFilter(SERVER_RECEIVER_ID);
            Handler h = new Handler(serverNameThread.getLooper());
            if (Build.VERSION.SDK_INT > 32) {
                context.registerReceiver(mServiceReceiver, filter, null, h, 2 /* RECEIVER_EXPORTED */);
            } else {
                context.registerReceiver(mServiceReceiver, filter, null, h);
            }
        } catch (Throwable t) {
            Log.w(TAG, "StartReceiver notice: " + t.getMessage());
        }
    }

    public static synchronized void StopReceiver(Context context) {
        if (context == null || mServiceReceiver == null) return;
        try {
            context.unregisterReceiver(mServiceReceiver);
        } catch (Throwable ignored) {
        }
        mServiceReceiver = null;
    }
}
