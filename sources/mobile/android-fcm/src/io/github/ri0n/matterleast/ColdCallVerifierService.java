// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import org.qtproject.qt.android.bindings.QtService;

// Runs in :call_verifier. No Activity, WebView, credentials or account data
// are passed across processes except the opaque IDs needed for verification.
public final class ColdCallVerifierService extends QtService {
    private static final int ID = 7123;
    private static final String CHANNEL = "call_verification";
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean started;
    private boolean ready;
    private Intent pending;
    private String nonce;
    private boolean dismiss;
    private static native void nativeVerify(String nonce, String user, String channel, String post, String expectedCall);

    public static String configuredServer(Context context) {
        int id = context.getResources().getIdentifier("matterleast_push_server", "string",
                context.getPackageName());
        return id == 0 ? "" : context.getString(id);
    }

    static void request(Context context, String nonce, String user, String channel, String post) {
        request(context, nonce, user, channel, post, "");
    }

    static void request(Context context, String nonce, String user, String channel, String post,
                        String expectedCall) {
        Intent intent = new Intent(context, ColdCallVerifierService.class)
                .putExtra("nonce", nonce).putExtra("user", user)
                .putExtra("channel", channel).putExtra("post", post)
                .putExtra("expected_call", expectedCall);
        try {
            context.startForegroundService(intent);
        } catch (RuntimeException denied) {
            // The generic notification remains available when Android denies
            // background FGS launch (including a downgraded FCM priority).
            android.util.Log.w("MatterLeast", "Cold call verification service unavailable");
        }
    }

    @Override public void onCreate() {
        // Promote before Qt library loading; the native initialization can
        // take longer than Android's foreground-service startup budget.
        try {
            NotificationManager manager = getSystemService(NotificationManager.class);
            manager.createNotificationChannel(new NotificationChannel(CHANNEL,
                    "Call verification", NotificationManager.IMPORTANCE_LOW));
            Notification notification = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.sym_call_incoming)
                    .setContentTitle("MatterLeast").setContentText("Checking incoming call")
                    .setVisibility(Notification.VISIBILITY_PRIVATE).setOngoing(true).build();
            if (Build.VERSION.SDK_INT >= 34)
                startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SHORT_SERVICE);
            else startForeground(ID, notification);
        } catch (RuntimeException denied) {
            // Do not enter QtServiceBase if Android refused the service.
            stopSelf();
            return;
        }
        super.onCreate();
        started = true;
        main.postDelayed(this::stopSelf, 15000);
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (!started || intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (nonce != null) return START_NOT_STICKY;
        nonce = intent.getStringExtra("nonce");
        if (nonce == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        pending = intent;
        dispatch();
        return START_NOT_STICKY;
    }

    public static void nativeReady(Context context) {
        if (!(context instanceof ColdCallVerifierService)) return;
        ColdCallVerifierService service = (ColdCallVerifierService) context;
        service.main.post(() -> {
            service.ready = true;
            service.dispatch();
        });
    }

    private void dispatch() {
        if (!started || !ready || pending == null) return;
        Intent intent = pending;
        pending = null;
        try {
            String expected = intent.getStringExtra("expected_call");
            if (expected == null) expected = "";
            dismiss = !expected.isEmpty();
            nativeVerify(nonce, intent.getStringExtra("user"),
                    intent.getStringExtra("channel"), intent.getStringExtra("post"), expected);
        } catch (UnsatisfiedLinkError notReady) {
            stopSelf();
        }
    }

    public static void complete(Context context, String nonce, String callId) {
        if (!(context instanceof ColdCallVerifierService)) return;
        ColdCallVerifierService service = (ColdCallVerifierService) context;
        service.main.post(() -> {
            if (!nonce.equals(service.nonce)) return;
            // Explicit private receiver in the main process. No server,
            // session credentials or caller content in the result.
            Intent result = new Intent(service, FcmPushService.VerifiedCallReceiver.class)
                    .putExtra("nonce", nonce).putExtra("call_id", callId);
            if (!service.dismiss) service.sendBroadcast(result);
            service.stopSelf();
        });
    }

    @Override public void onDestroy() {
        main.removeCallbacksAndMessages(null);
        stopForeground(STOP_FOREGROUND_REMOVE);
        // QtServiceBase explicitly terminates its OWN process.
        super.onDestroy();
    }
}
