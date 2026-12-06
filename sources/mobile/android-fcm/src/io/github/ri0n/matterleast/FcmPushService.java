// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.BroadcastReceiver;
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
    private static native void nativeTokenChanged(String user, String token);
    private static String desiredUser = "";
    private static boolean refreshing;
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

    private static void publishToken(String user, String token) {
        try {
            nativeTokenChanged(user, token);
        } catch (UnsatisfiedLinkError notReady) {
            // Qt may be absent; authenticated startup asks again.
        }
    }

    private static String digest(String token) {
        try {
            return android.util.Base64.encodeToString(java.security.MessageDigest.getInstance("SHA-256")
                    .digest(token.getBytes(java.nio.charset.StandardCharsets.UTF_8)),
                    android.util.Base64.NO_WRAP);
        } catch (java.security.NoSuchAlgorithmException impossible) {
            throw new IllegalStateException(impossible);
        }
    }

    // The device token is scoped to the installation by FCM, not to a
    // Mattermost user. Persist ownership BEFORE handing it to Qt for attach:
    // even an interrupted HTTP request may already have registered it.
    public static synchronized void refreshToken(Context context, String user) {
        Context app = context.getApplicationContext();
        desiredUser = validId(user) && allowed(app) && !configuredServer(app).isEmpty() ? user : "";
        if (desiredUser.isEmpty()) {
            bindRecipient(app, "");
            publishToken("", "");
            return;
        }
        if (refreshing) return;
        SharedPreferences p = prefs(app);
        String previous = p.getString("owner", p.getString("recipient", ""));
        String previousDigest = p.getString("token_digest", "");
        String requested = desiredUser;
        boolean rotate = !previous.isEmpty() && !previous.equals(requested);
        if (rotate) bindRecipient(app, "");
        refreshing = true;
        try {
            FirebaseMessaging messaging = FirebaseMessaging.getInstance();
            if (rotate) {
                messaging.deleteToken().addOnCompleteListener(task -> {
                    synchronized (FcmPushService.class) {
                        if (!task.isSuccessful() || !requested.equals(desiredUser)) {
                            finishRefresh(app, requested, false);
                            return;
                        }
                        fetchToken(app, messaging, requested, previousDigest);
                    }
                });
            } else {
                fetchToken(app, messaging, requested, "");
            }
        } catch (RuntimeException error) {
            finishRefresh(app, requested, false);
        }
    }

    private static void fetchToken(Context app, FirebaseMessaging messaging, String user, String forbiddenDigest) {
        messaging.getToken().addOnCompleteListener(task -> {
            synchronized (FcmPushService.class) {
                boolean ok = false;
                if (task.isSuccessful() && user.equals(desiredUser) && allowed(app)) {
                    String token = task.getResult();
                    if (token != null && !token.isEmpty() && !digest(token).equals(forbiddenDigest)) {
                        // A claim survives both local unbinding and process death.
                        ok = prefs(app).edit().putString("owner", user)
                                .putString("token_digest", digest(token)).commit();
                        if (ok) publishToken(user, token);
                    }
                }
                finishRefresh(app, user, ok);
            }
        });
    }

    private static void finishRefresh(Context app, String user, boolean ok) {
        refreshing = false;
        if (!user.equals(desiredUser)) {
            if (!desiredUser.isEmpty()) refreshToken(app, desiredUser);
        } else if (!ok) {
            bindRecipient(app, "");
            publishToken(user, "");
            android.util.Log.w("MatterLeast", "FCM token refresh/rotation failed");
        }
    }

    @Override public void onNewToken(String token) {
        // Do not attach a token from an asynchronous callback to a different
        // account. The serialized refresh path validates the desired owner.
        synchronized (FcmPushService.class) {
            if (!desiredUser.isEmpty()) refreshToken(this, desiredUser);
        }
    }

    public static synchronized void bindRecipient(Context context, String user) {
        SharedPreferences p = prefs(context);
        if (!user.isEmpty() && (!user.equals(p.getString("owner", ""))
                || !user.equals(desiredUser) || !allowed(context))) return;
        if (user.equals(p.getString("recipient", ""))) return;
        // Never erase token ownership when disabling local notifications.
        p.edit().putString("recipient", user)
                .putLong("bound_at", System.currentTimeMillis())
                .remove("nonce").remove("post").remove("channel").remove("timestamp").remove("call").commit();
        realtime.clear();
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        if (manager != null) manager.cancel(ID);
    }

    public static synchronized void validateRecipient(Context context, String user) {
        if (!user.equals(prefs(context).getString("recipient", ""))) bindRecipient(context, "");
    }

    public static synchronized boolean markRealtime(Context context, String user, String post, boolean call) {
        SharedPreferences p = prefs(context);
        if (!user.equals(p.getString("recipient", "")) || !validId(post)) return false;
        realtime.put(post, true);
        while (realtime.size() > 64) realtime.remove(realtime.keySet().iterator().next());
        boolean matches = post.equals(p.getString("post", ""));
        if (call && matches) {
            p.edit().remove("nonce").remove("post").remove("channel")
                    .remove("timestamp").remove("call").commit();
            NotificationManager manager = context.getSystemService(NotificationManager.class);
            if (manager != null) manager.cancel(ID);
        }
        // Real authenticated call UI takes precedence over the generic hint.
        return !call && matches;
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
            long now = System.currentTimeMillis();
            long sent = message.getSentTime();
            if (sent <= 0 || sent > now + 60000 || now - sent > MAX_AGE
                    || sent < p.getLong("bound_at", 0)) return;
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
            boolean call = "calls".equals(message.getData().get("sub_type"));
            boolean nativeAvailable = false;
            if (call) {
                if (now - sent > 30000) return;
                // Qt may be alive even when the Activity is not visible. The
                // authenticated Calls API, not FCM data, admits the invitation.
                try {
                    nativeAvailable = nativeCallHint(p.getString("recipient", ""), channel, post);
                } catch (UnsatisfiedLinkError notReady) {}
            }
            if (foreground) return;
            String nonce = UUID.randomUUID().toString();
            if (!p.edit().putString("nonce", nonce).putString("post", post)
                    .putString("channel", channel).putBoolean("call", call).putLong("timestamp", now).commit()) return;
            if (!postHint(this, nonce, call, false, 0)) {
                p.edit().remove("nonce").remove("post").remove("channel").remove("timestamp").commit();
                return;
            }
            if (call && !nativeAvailable && message.getPriority() == RemoteMessage.PRIORITY_HIGH)
                ColdCallVerifierService.request(this, nonce, p.getString("recipient", ""), channel, post);
        }
    }

    // A verified notification replaces the same generic push. Do not grant
    // microphone, Telecom or accept authority from the verifier result.
    private static boolean postHint(Context context, String nonce, boolean call,
                                    boolean verified, long remaining) {
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        String channelId = verified ? "verified_call_activity" : CHANNEL;
        NotificationChannel channel = new NotificationChannel(channelId,
                verified ? "Verified incoming calls" : "Push activity",
                verified ? NotificationManager.IMPORTANCE_HIGH : NotificationManager.IMPORTANCE_DEFAULT);
        channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        manager.createNotificationChannel(channel);
        Intent open = new Intent().setClassName(context, "io.github.ri0n.matterleast.MatterLeastActivity")
                .setAction(OPEN).setData(Uri.parse("matterleast-push:" + nonce))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                        | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        PendingIntent tap = PendingIntent.getActivity(context, ID, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        Notification.Builder builder = new Notification.Builder(context, channelId)
                .setSmallIcon(verified ? android.R.drawable.sym_call_incoming : android.R.drawable.stat_notify_chat)
                .setContentTitle("MatterLeast")
                .setContentText(verified ? "Incoming audio call. Open to answer."
                        : call ? "Call activity. Open to check." : "New activity")
                .setContentIntent(tap).setAutoCancel(true)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(verified ? Notification.CATEGORY_CALL : Notification.CATEGORY_MESSAGE);
        if (verified) builder.setTimeoutAfter(remaining);
        try {
            if (verified) manager.cancel(ID);
            manager.notify(ID, builder.build());
            return true;
        } catch (SecurityException denied) {
            return false;
        }
    }

    public static final class VerifiedCallReceiver extends BroadcastReceiver {
        @Override public void onReceive(Context context, Intent result) {
            synchronized (FcmPushService.class) {
                SharedPreferences p = prefs(context);
                String nonce = result.getStringExtra("nonce");
                String user = p.getString("recipient", "");
                if (nonce == null || !nonce.equals(p.getString("nonce", ""))
                        || !p.getBoolean("call", false) || !validId(user) || !allowed(context)) return;
                long age = System.currentTimeMillis() - p.getLong("timestamp", 0);
                if (age < 0 || age >= 30000 || !result.getBooleanExtra("verified", false)) return;
                // If Qt started during verification, route to its live
                // authenticated invitation owner instead of a second alert.
                try {
                    if (nativeCallHint(user, p.getString("channel", ""), p.getString("post", ""))) return;
                } catch (UnsatisfiedLinkError notReady) {}
                if (!foreground) postHint(context, nonce, true, true, 30000 - age);
            }
        }
    }
}
