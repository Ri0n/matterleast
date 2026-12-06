// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import com.google.firebase.messaging.FirebaseMessaging;
import com.google.firebase.messaging.FirebaseMessagingService;
import com.google.firebase.messaging.RemoteMessage;

// Optional transport. Push content is not an authenticated Mattermost event.
// Until account reconciliation exists, show only a coalesced generic hint.
public final class FcmPushService extends FirebaseMessagingService {
    private static final String CHANNEL = "push_activity";
    private static final int ID = 7122;
    private static volatile boolean foreground;
    private static native void nativeTokenChanged(String token);

    public static String configuredServer(Context context) {
        int id = context.getResources().getIdentifier("matterleast_push_server", "string",
                context.getPackageName());
        return id == 0 ? "" : context.getString(id);
    }

    public static void setForeground(boolean value) {
        foreground = value;
    }

    private static boolean allowed(Context context) {
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        return manager != null && manager.areNotificationsEnabled()
                && (Build.VERSION.SDK_INT < 33 || context.checkSelfPermission(
                        Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED);
    }

    private static void publishToken(String token) {
        if (token == null || token.isEmpty()) return;
        try {
            nativeTokenChanged(token);
        } catch (UnsatisfiedLinkError notReady) {
            // Qt may not be loaded. getToken on the next authenticated startup
            // obtains the latest value again; do not store server credentials.
        }
    }

    public static void refreshToken(Context context) {
        if (!allowed(context) || configuredServer(context).isEmpty()) return;
        try {
            FirebaseMessaging.getInstance().getToken().addOnSuccessListener(FcmPushService::publishToken)
                .addOnFailureListener(error -> android.util.Log.w("MatterLeast",
                        "FCM token retrieval failed"));
        } catch (RuntimeException error) {
            android.util.Log.w("MatterLeast", "FCM not initialized");
        }
    }

    @Override public void onNewToken(String token) {
        publishToken(token);
    }

    @Override public void onMessageReceived(RemoteMessage message) {
        if (foreground || !allowed(this) || configuredServer(this).isEmpty()
                || !"message".equals(message.getData().get("type"))) return;
        NotificationManager manager = getSystemService(NotificationManager.class);
        NotificationChannel channel = new NotificationChannel(CHANNEL, "Push activity",
                NotificationManager.IMPORTANCE_DEFAULT);
        channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        manager.createNotificationChannel(channel);
        Intent open = new Intent().setClassName(this, "io.github.ri0n.matterleast.MatterLeastActivity")
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent tap = PendingIntent.getActivity(this, ID, open, PendingIntent.FLAG_IMMUTABLE);
        Notification notification = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_chat)
                .setContentTitle("MatterLeast")
                .setContentText("New activity. Open MatterLeast to synchronize.")
                .setContentIntent(tap).setAutoCancel(true)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(Notification.CATEGORY_MESSAGE).build();
        try {
            manager.notify(ID, notification);
        } catch (SecurityException denied) {}
    }
}
