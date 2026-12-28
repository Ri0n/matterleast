// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;

import java.io.File;
import java.io.FileInputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.Arrays;

public final class ApkInstaller extends BroadcastReceiver {
    private static final int FAILED = 0, BUSY = 1, INVALID = 2;
    private static volatile int state;
    private static volatile int activeSession = -1;

    public static int status() { return state; }

    public static boolean unmeteredWifi(Context context) {
        ConnectivityManager cm = context.getSystemService(ConnectivityManager.class);
        NetworkCapabilities caps = cm.getNetworkCapabilities(cm.getActiveNetwork());
        return caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
            && caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED);
    }

    public static int install(Context context, String path, String version, String hash) {
        try {
            if (!context.getPackageManager().canRequestPackageInstalls()) {
                context.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + context.getPackageName())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                return 2;
            }
            Context app = context.getApplicationContext();
            state = BUSY;
            new Thread(() -> prepare(app, new File(path), version, hash), "ApkInstaller").start();
            return BUSY;
        } catch (RuntimeException error) {
            return FAILED;
        }
    }

    private static void prepare(Context app, File file, String version, String hash) {
        PackageManager pm = app.getPackageManager();
        PackageInstaller installer = pm.getPackageInstaller();
        int id = -1;
        boolean committed = false;
        int failure = INVALID;
        try {
            PackageInfo current = pm.getPackageInfo(app.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES);
            PackageInfo apk = pm.getPackageArchiveInfo(file.getPath(), PackageManager.GET_SIGNING_CERTIFICATES);
            if (apk == null || !current.packageName.equals(apk.packageName)
                    || !version.equals(apk.versionName) || apk.getLongVersionCode() < current.getLongVersionCode()
                    || apk.signingInfo == null || current.signingInfo == null
                    || !Arrays.equals(current.signingInfo.getApkContentsSigners(), apk.signingInfo.getApkContentsSigners()))
                return;

            failure = FAILED;
            PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(
                PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            params.setAppPackageName(current.packageName);
            if (Build.VERSION.SDK_INT >= 31)
                params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED);
            id = installer.createSession(params);
            try (PackageInstaller.Session session = installer.openSession(id)) {
                MessageDigest digest = MessageDigest.getInstance("SHA-256");
                try (FileInputStream in = new FileInputStream(file);
                     OutputStream out = session.openWrite("base.apk", 0, file.length())) {
                    byte[] buffer = new byte[128 * 1024];
                    for (int n; (n = in.read(buffer)) != -1;) {
                        digest.update(buffer, 0, n);
                        out.write(buffer, 0, n);
                    }
                    session.fsync(out);
                }
                StringBuilder actual = new StringBuilder();
                for (byte b : digest.digest()) actual.append(String.format("%02x", b & 255));
                if (!hash.equals(actual.toString())) {
                    failure = INVALID;
                    return;
                }
                int flags = PendingIntent.FLAG_UPDATE_CURRENT;
                if (Build.VERSION.SDK_INT >= 31) flags |= PendingIntent.FLAG_MUTABLE;
                PendingIntent callback = PendingIntent.getBroadcast(app, id,
                    new Intent(app, ApkInstaller.class), flags);
                activeSession = id;
                session.commit(callback.getIntentSender());
                committed = true;
            }
        } catch (Exception error) {
            // The UI offers retry without exposing file paths or package details.
        } finally {
            if (!committed) {
                if (id >= 0) {
                    try { installer.abandonSession(id); } catch (RuntimeException ignored) {}
                }
                state = failure;
            }
        }
    }

    @Override public void onReceive(Context context, Intent intent) {
        int id = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1);
        if (id < 0 || (activeSession >= 0 && id != activeSession)) return;
        int result = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (result == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = intent.getParcelableExtra(Intent.EXTRA_INTENT);
            try {
                context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                return;
            } catch (RuntimeException error) {
                context.getPackageManager().getPackageInstaller().abandonSession(id);
            }
        }
        if (result != PackageInstaller.STATUS_SUCCESS) state = FAILED;
    }
}
