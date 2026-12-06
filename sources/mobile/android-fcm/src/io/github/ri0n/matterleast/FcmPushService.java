// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import com.google.firebase.messaging.FirebaseMessaging;
import com.google.firebase.messaging.FirebaseMessagingService;
import com.google.firebase.messaging.RemoteMessage;
import java.util.LinkedHashMap;
import java.util.UUID;
import org.json.JSONObject;

// A push is a navigation hint, never an authenticated event. Keep one
// coalesced, opaque notification and no message content or server credentials.
public final class FcmPushService extends FirebaseMessagingService {
    private static final String CHANNEL = "push_activity";
    private static final String OPEN = "io.github.ri0n.matterleast.OPEN_PUSH";
    private static final int ID = 7122;
    private static final long MAX_AGE = 24L * 60 * 60 * 1000;
    private static final LinkedHashMap<String, Boolean> realtime = new LinkedHashMap<>();
    private static volatile boolean foreground;
    private static native void nativeTokenChanged(String token);
    private static native boolean nativeCallHint(String user, String channel, String post);

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("push_hint", Context.MODE_PRIVATE);
    }

    private static boolean validId(String id) {
        return id != null && id.matches("[a-z0-9]{26}");
    }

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
        if (token == null) return;
        try {
            nativeTokenChanged(token);
        } catch (UnsatisfiedLinkError notReady) {
            // Qt can be absent; the next authenticated startup asks again.
        }
    }

    public static void refreshToken(Context context) {
        if (!allowed(context) || configuredServer(context).isEmpty()) {
            publishToken("");
            return;
        }
        try {
            FirebaseMessaging.getInstance().getToken().addOnSuccessListener(token -> {
                publishToken(allowed(context) ? token : "");
            }).addOnFailureListener(error -> android.util.Log.w("MatterLeast",
                        "FCM token retrieval failed"));
        } catch (RuntimeException error) {
            android.util.Log.w("MatterLeast", "FCM not initialized");
        }
    }

    @Override public void onNewToken(String token) {
        publishToken(allowed(this) ? token : "");
    }

    // Only the single unambiguous, successfully registered recipient is
    // admitted. Mattermost sender_id identifies the AUTHOR, not the recipient.
    public static synchronized void bindRecipient(Context context, String user) {
        SharedPreferences p = prefs(context);
        if (user.equals(p.getString("recipient", ""))) return;
        p.edit().clear().putString("recipient", user).commit();
        realtime.clear();
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        if (manager != null) manager.cancel(ID);
    }

    public static synchronized boolean markRealtime(Context context, String user, String post) {
        SharedPreferences p = prefs(context);
        if (!user.equals(p.getString("recipient", "")) || !validId(post)) return false;
        realtime.put(post, true);
        while (realtime.size() > 64) realtime.remove(realtime.keySet().iterator().next());
        // If push already won, keep its notification rather than ringing twice.
        return post.equals(p.getString("post", ""));
    }

    public static synchronized String takeOpenedHint(Context context) {
        if (!(context instanceof Activity)) return "";
        Activity activity = (Activity) context;
        Intent intent = activity.getIntent();
        if (intent == null || !OPEN.equals(intent.getAction()) || intent.getData() == null) return "";
        SharedPreferences p = prefs(context);
        String nonce = intent.getData().getSchemeSpecificPart();
        if (nonce == null || !nonce.equals(p.getString("nonce", ""))) return "";
        String user = p.getString("recipient", "");
        String post = p.getString("post", "");
        String channel = p.getString("channel", "");
        long timestamp = p.getLong("timestamp", 0);
        boolean call = p.getBoolean("call", false);
        p.edit().remove("nonce").remove("post").remove("channel").remove("timestamp").commit();
        long age = System.currentTimeMillis() - timestamp;
        if (!validId(user) || !validId(post) || !validId(channel) || age < 0 || age > MAX_AGE) return "";
        try {
            return new JSONObject().put("user", user).put("post", post)
                    .put("channel", channel).put("call", call && age <= 30000).toString();
        } catch (org.json.JSONException invalid) {
            return "";
        }
    }

    @Override public void onMessageReceived(RemoteMessage message) {
        synchronized (FcmPushService.class) {
            SharedPreferences p = prefs(this);
            if (!validId(p.getString("recipient", "")) || !allowed(this)
                    || configuredServer(this).isEmpty()) return;
            String type = message.getData().get("type");
            String channel = message.getData().get("channel_id");
            String post = message.getData().get("post_id");
            NotificationManager manager = getSystemService(NotificationManager.class);
            if ("clear".equals(type)) {
                if (validId(channel) && channel.equals(p.getString("channel", ""))) {
                    p.edit().remove("nonce").remove("post").remove("channel").remove("timestamp").commit();
                    manager.cancel(ID);
                }
                return;
            }
            // Calls must be verified against the active call on the server.
            // Do not synthesize a Telecom invitation from a push.
            if (!"message".equals(type) || !validId(channel) || !validId(post)
                    || realtime.containsKey(post) || post.equals(p.getString("post", ""))) return;
            long now = System.currentTimeMillis();
            long sent = message.getSentTime();
            if (sent <= 0 || sent > now + 60000 || now - sent > MAX_AGE) return;
            boolean call = "calls".equals(message.getData().get("sub_type"));
            if (call) {
                if (now - sent > 30000) return;
                // Qt may be alive even when the Activity is not visible. The
                // authenticated Calls API, not FCM data, admits the invitation.
                try {
                    nativeCallHint(p.getString("recipient", ""), channel, post);
                } catch (UnsatisfiedLinkError notReady) {}
            }
            if (foreground) return;
            String nonce = UUID.randomUUID().toString();
            if (!p.edit().putString("nonce", nonce).putString("post", post)
                    .putString("channel", channel).putBoolean("call", call).putLong("timestamp", now).commit()) return;
            NotificationChannel notificationChannel = new NotificationChannel(CHANNEL, "Push activity",
                    NotificationManager.IMPORTANCE_DEFAULT);
            notificationChannel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
            manager.createNotificationChannel(notificationChannel);
            Intent open = new Intent().setClassName(this, "io.github.ri0n.matterleast.MatterLeastActivity")
                    .setAction(OPEN).setData(Uri.parse("matterleast-push:" + nonce))
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                            | Intent.FLAG_ACTIVITY_CLEAR_TOP);
            PendingIntent tap = PendingIntent.getActivity(this, ID, open,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
            Notification notification = new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(android.R.drawable.stat_notify_chat)
                    .setContentTitle("MatterLeast")
                    .setContentText(call ? "Call activity. Open to check." : "New activity")
                    .setContentIntent(tap).setAutoCancel(true)
                    .setVisibility(Notification.VISIBILITY_PRIVATE)
                    .setCategory(Notification.CATEGORY_MESSAGE).build();
            try {
                manager.notify(ID, notification);
            } catch (SecurityException denied) {
                p.edit().remove("nonce").remove("post").remove("channel").remove("timestamp").commit();
            }
        }
    }
}
