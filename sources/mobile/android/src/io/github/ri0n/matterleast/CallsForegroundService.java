// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

// Only the active audio media engine may start this service. No permanent
// background connection, persisted call, or microphone capture in Java.
public final class CallsForegroundService extends Service {
    private static final String CHANNEL = "active_calls";
    private static final String TOKEN = "media_token";
    private static final String END = "end_call";
    private static final int ID = 7121;
    private static String requested;
    private static volatile String running;
    private String promotedToken;

    static boolean start(Context context, String token) {
        requested = token;
        try {
            context.startForegroundService(new Intent(context, CallsForegroundService.class)
                    .putExtra(TOKEN, token));
            return true;
        } catch (RuntimeException error) {
            requested = null;
            android.util.Log.w("MatterLeast", "Could not start call foreground service", error);
            return false;
        }
    }

    static void stop(Context context, String token) {
        if (!token.equals(requested)) return;
        requested = null;
        running = null;
        CallsConnectionService.finishMedia(token);
        context.stopService(new Intent(context, CallsForegroundService.class));
    }

    public static boolean running() { return running != null; }

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String token = intent == null ? null : intent.getStringExtra(TOKEN);
        if (token == null || !token.equals(requested)) {
            if (requested == null) stopSelf(startId);
            return START_NOT_STICKY;
        }
        if (END.equals(intent.getAction())) {
            CallsWebView.requestHangup(token);
            return START_NOT_STICKY;
        }
        if (token.equals(promotedToken) && token.equals(running)) return START_NOT_STICKY;
        try {
            NotificationManager manager = getSystemService(NotificationManager.class);
            NotificationChannel channel = new NotificationChannel(
                    CHANNEL, "Active calls", NotificationManager.IMPORTANCE_LOW);
            channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
            manager.createNotificationChannel(channel);
            Intent open = new Intent().setClassName(this, "io.github.ri0n.matterleast.MatterLeastActivity")
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                            | Intent.FLAG_ACTIVITY_CLEAR_TOP);
            PendingIntent tap = PendingIntent.getActivity(this, ID, open, PendingIntent.FLAG_IMMUTABLE);
            Intent end = new Intent(this, CallsForegroundService.class).setAction(END)
                    .putExtra(TOKEN, token).setData(android.net.Uri.parse("matterleast-media:" + token));
            PendingIntent hangup = PendingIntent.getService(this, ID, end,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
            Notification notification = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.sym_call_outgoing)
                    .setContentTitle("MatterLeast")
                    .setContentText("Audio call in progress")
                    .setContentIntent(tap)
                    .setCategory(Notification.CATEGORY_CALL)
                    .setVisibility(Notification.VISIBILITY_PRIVATE)
                    .setOngoing(true)
                    .addAction(new Notification.Action.Builder(null, "Hang up", hangup).build())
                    .build();
            if (Build.VERSION.SDK_INT >= 30)
                startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
            else
                startForeground(ID, notification);
            promotedToken = token;
            running = token;
            int admission = CallsConnectionService.reportMedia(this, token);
            if (admission == 0) CallsWebView.serviceReady(token);
            else if (admission == 2)
                throw new IllegalStateException("Telecom refused the call");
        } catch (RuntimeException error) {
            running = null;
            CallsWebView.serviceFailed(token, "Could not start microphone foreground service");
            stopSelf(startId);
        }
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        String token = promotedToken;
        if (token != null && token.equals(running)) running = null;
        if (token != null && token.equals(requested)) {
            requested = null;
            CallsConnectionService.finishMedia(token);
            CallsWebView.serviceFailed(token, "Android call foreground service stopped");
        }
        super.onDestroy();
    }
}
