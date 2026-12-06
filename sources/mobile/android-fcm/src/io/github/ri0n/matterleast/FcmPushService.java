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
import java.util.LinkedHashSet;
import java.util.UUID;
import org.json.JSONObject;

// A push is a navigation hint, never an authenticated event. Keep one
// coalesced, opaque notification and no message content or server credentials.
public final class FcmPushService extends FirebaseMessagingService {
    private static final String CHANNEL = "push_activity";
    private static final String OPEN = "io.github.ri0n.matterleast.OPEN_PUSH";
    private static final String DECLINE = "io.github.ri0n.matterleast.DECLINE_PUSH_CALL";
    private static final int ID = 7122;
    private static final long MAX_AGE = 24L * 60 * 60 * 1000;
    private static final LinkedHashSet<String> realtime = new LinkedHashSet<>();
    private static final long CALL_AGE = 30000;
    private static volatile boolean foreground;
    private static native void nativeTokenChanged(String user, String token);
    private static String desiredUser = "";
    private static boolean refreshing;
    private static native boolean nativeCallHint(String user, String channel, String post);

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("push_hint", Context.MODE_PRIVATE);
    }

    private static void forgetHint(SharedPreferences p, boolean finishCall) {
        String nonce = p.getString("nonce", "");
        if (finishCall && !nonce.isEmpty()) CallsConnectionService.finishCold(nonce);
        p.edit().remove("nonce").remove("post").remove("channel").remove("timestamp")
                .remove("call").remove("verified_call_id").commit();
    }

    private static void rememberRealtime(String post) {
        realtime.add(post);
        while (realtime.size() > 64) realtime.remove(realtime.iterator().next());
    }

    private static long remainingCall(SharedPreferences p) {
        if (!p.getBoolean("call", false)) return 0;
        long age = System.currentTimeMillis() - p.getLong("timestamp", 0);
        return age < 0 ? 0 : Math.max(0, CALL_AGE - age);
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
        forgetHint(p, true);
        p.edit().putString("recipient", user)
                .putLong("bound_at", System.currentTimeMillis()).commit();
        realtime.clear();
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        if (manager != null) manager.cancel(ID);
    }

    public static synchronized void validateRecipient(Context context, String user) {
        if (!user.equals(desiredUser)) desiredUser = "";
        if (!user.equals(prefs(context).getString("recipient", ""))) bindRecipient(context, "");
    }

    public static synchronized boolean markRealtime(Context context, String user, String post, boolean call) {
        SharedPreferences p = prefs(context);
        if (!user.equals(p.getString("recipient", "")) || !validId(post)) return false;
        rememberRealtime(post);
        boolean matches = post.equals(p.getString("post", ""));
        if (call && matches) {
            // Keep a verified cold nonce until it can be claimed by Qt or
            // consumed by an Activity intent. The generic notification goes.
            if (!validId(p.getString("verified_call_id", ""))) forgetHint(p, true);
            NotificationManager manager = context.getSystemService(NotificationManager.class);
            if (manager != null) manager.cancel(ID);
        }
        // Real authenticated call UI takes precedence over the generic hint.
        return !call && matches;
    }

    public static synchronized String matchingColdToken(Context context, String user, String channel, String post, String callId) {
        SharedPreferences p = prefs(context);
        if (!user.equals(p.getString("recipient", "")) || !channel.equals(p.getString("channel", ""))
                || !post.equals(p.getString("post", ""))
                || !callId.equals(p.getString("verified_call_id", ""))) return "";
        String nonce = p.getString("nonce", "");
        return CallsConnectionService.isCold(nonce) ? nonce : "";
    }

    public static synchronized String takeOpenedHint(Context context) {
        if (!(context instanceof Activity)) return "";
        Activity activity = (Activity) context;
        Intent intent = activity.getIntent();
        if (intent == null || !OPEN.equals(intent.getAction()) || intent.getData() == null) return "";
        SharedPreferences p = prefs(context);
        String actionToken = intent.getData().getSchemeSpecificPart();
        if (actionToken == null) return "";
        boolean accept = actionToken.endsWith(":accept");
        String nonce = accept ? actionToken.substring(0, actionToken.length() - 7) : actionToken;
        if (!nonce.equals(p.getString("nonce", ""))) return "";
        String user = p.getString("recipient", "");
        String post = p.getString("post", "");
        String channel = p.getString("channel", "");
        long timestamp = p.getLong("timestamp", 0);
        boolean call = p.getBoolean("call", false);
        String verified = p.getString("verified_call_id", "");
        forgetHint(p, false);
        long age = System.currentTimeMillis() - timestamp;
        if (!validId(user) || !validId(post) || !validId(channel) || age < 0 || age > MAX_AGE) return "";
        try {
            return new JSONObject().put("user", user).put("post", post)
                    .put("channel", channel).put("call", call && age < CALL_AGE)
                    .put("nonce", nonce).put("call_id", verified)
                    .put("accept", accept && validId(verified) && age < CALL_AGE)
                    .put("remaining_ms", Math.max(0, CALL_AGE - age)).toString();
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
                // A chat read/clear is not a call_end or user dismissal.
                if (!p.getBoolean("call", false) && validId(channel)
                        && channel.equals(p.getString("channel", ""))) {
                    forgetHint(p, true);
                    manager.cancel(ID);
                }
                return;
            }
            // Calls must be verified against the active call on the server.
            // Do not synthesize a Telecom invitation from a push.
            if (!"message".equals(type) || !validId(channel) || !validId(post)
                    || realtime.contains(post) || post.equals(p.getString("post", ""))) return;
            boolean call = "calls".equals(message.getData().get("sub_type"));
            boolean nativeAvailable = false;
            if (call) {
                if (now - sent >= CALL_AGE) return;
                // Qt may be alive even when the Activity is not visible. The
                // authenticated Calls API, not FCM data, admits the invitation.
                try {
                    nativeAvailable = nativeCallHint(p.getString("recipient", ""), channel, post);
                } catch (UnsatisfiedLinkError notReady) {}
            }
            if (foreground) return;
            // Do not evict a call being verified, or a fallback ringing call,
            // merely because an unrelated chat message arrived.
            if (remainingCall(p) > 0) return;
            forgetHint(p, true);
            String nonce = UUID.randomUUID().toString();
            if (!p.edit().putString("nonce", nonce).putString("post", post)
                    .putString("channel", channel).putBoolean("call", call).putLong("timestamp", call ? Math.min(now, sent) : now).commit()) return;
            if (!postHint(this, nonce, call, false, call ? remainingCall(p) : 0)) {
                forgetHint(p, true);
                return;
            }
            if (call && !nativeAvailable && message.getPriority() == RemoteMessage.PRIORITY_HIGH)
                ColdCallVerifierService.request(this, nonce, p.getString("recipient", ""), channel, post);
        }
    }

    // Generic hints also serve as fallback when Telecom is unavailable.
    private static boolean postHint(Context context, String nonce, boolean call,
                                    boolean verified, long remaining) {
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        String channelId = verified ? "verified_call_activity" : call ? "call_hint" : CHANNEL;
        NotificationChannel channel = new NotificationChannel(channelId,
                verified ? "Verified incoming calls" : call ? "Checking incoming calls" : "Push activity",
                verified ? NotificationManager.IMPORTANCE_HIGH
                        : call ? NotificationManager.IMPORTANCE_LOW : NotificationManager.IMPORTANCE_DEFAULT);
        channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        manager.createNotificationChannel(channel);
        PendingIntent tap = actionIntent(context, nonce, "");
        Notification.Builder builder = new Notification.Builder(context, channelId)
                .setSmallIcon(verified ? android.R.drawable.sym_call_incoming : android.R.drawable.stat_notify_chat)
                .setContentTitle("MatterLeast")
                .setContentText(verified ? "Incoming audio call. Open to answer."
                        : call ? "Call activity. Open to check." : "New activity")
                .setContentIntent(tap).setAutoCancel(true)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(verified ? Notification.CATEGORY_CALL : Notification.CATEGORY_MESSAGE);
        if (call) {
            if (remaining <= 0) return false;
            builder.setTimeoutAfter(remaining);
        }
        if (verified)
            CallNotifications.incomingStyle(builder, "MatterLeast", actionIntent(context, nonce, "decline"),
                    actionIntent(context, nonce, "accept"), remaining);
        try {
            if (verified) manager.cancel(ID);
            manager.notify(ID, builder.build());
            return true;
        } catch (SecurityException denied) {
            return false;
        }
    }

    private static PendingIntent actionIntent(Context context, String nonce, String action) {
        if ("decline".equals(action)) {
            Intent reject = new Intent(context, VerifiedCallReceiver.class).setAction(DECLINE)
                    .setData(Uri.parse("matterleast-push:" + nonce));
            return PendingIntent.getBroadcast(context, ID, reject,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        }
        Intent open = new Intent().setClassName(context, "io.github.ri0n.matterleast.MatterLeastActivity")
                .setAction(OPEN).setData(Uri.parse("matterleast-push:" + nonce
                        + ("accept".equals(action) ? ":accept" : "")))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                        | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(context, ID, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
    }

    private static synchronized void declineCold(Context context, String nonce, boolean userAction) {
        SharedPreferences p = prefs(context);
        if (nonce == null || !nonce.equals(p.getString("nonce", ""))
                || !validId(p.getString("verified_call_id", ""))) return;
        String post = p.getString("post", "");
        String user = p.getString("recipient", "");
        String channel = p.getString("channel", "");
        String callId = p.getString("verified_call_id", "");
        long age = System.currentTimeMillis() - p.getLong("timestamp", 0);
        boolean claimed = CallsConnectionService.isClaimedIncoming(nonce);
        if (claimed && userAction) CallNotifications.dispatchNotificationAction(nonce + ":decline");
        rememberRealtime(post);
        forgetHint(p, true);
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        if (manager != null) manager.cancel(ID);
        if (userAction && !claimed && age >= 0 && age < CALL_AGE
                && validId(user) && validId(channel) && validId(post))
            ColdCallVerifierService.request(context, nonce, user, channel, post, callId);
    }

    public static final class VerifiedCallReceiver extends BroadcastReceiver {
        @Override public void onReceive(Context context, Intent result) {
            if (DECLINE.equals(result.getAction())) {
                declineCold(context, result.getData() == null ? null : result.getData().getSchemeSpecificPart(), true);
                return;
            }
            synchronized (FcmPushService.class) {
                SharedPreferences p = prefs(context);
                String nonce = result.getStringExtra("nonce");
                String user = p.getString("recipient", "");
                if (nonce == null || !nonce.equals(p.getString("nonce", ""))
                        || !p.getBoolean("call", false) || !validId(user) || !allowed(context)) return;
                long age = System.currentTimeMillis() - p.getLong("timestamp", 0);
                String callId = result.getStringExtra("call_id");
                if (age < 0 || age >= CALL_AGE) return;
                if (!validId(callId)) {
                    // Negative/failed verification cannot leave a stale
                    // checking hint blocking the next call.
                    forgetHint(p, true);
                    NotificationManager manager = context.getSystemService(NotificationManager.class);
                    if (manager != null) manager.cancel(ID);
                    return;
                }
                // If Qt started during verification, route to its live
                // authenticated invitation owner instead of a second alert.
                try {
                    if (nativeCallHint(user, p.getString("channel", ""), p.getString("post", ""))) return;
                } catch (UnsatisfiedLinkError notReady) {}
                if (foreground || !p.edit().putString("verified_call_id", callId).commit()) return;
                Context app = context.getApplicationContext();
                CallNotifications.ensureChannels(app);
                int admission = CallsConnectionService.reportIncoming(app, nonce, "Incoming audio call",
                        "MatterLeast", (int) (CALL_AGE - age), new CallsConnectionService.ColdActions() {
                    @Override public PendingIntent intent(String action) {
                        return actionIntent(app, nonce, action);
                    }
                    @Override public void rejected(boolean userAction) {
                        declineCold(app, nonce, userAction);
                    }
                });
                if (admission == 0) {
                    if (!postHint(app, nonce, true, true, CALL_AGE - age)) forgetHint(p, false);
                } else {
                    NotificationManager manager = app.getSystemService(NotificationManager.class);
                    if (manager != null) manager.cancel(ID);
                    if (admission == 2) forgetHint(p, false);
                }
            }
        }
    }
}
