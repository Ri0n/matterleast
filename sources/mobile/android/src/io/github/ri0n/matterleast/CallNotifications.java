// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Person;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.Ringtone;
import android.os.Handler;
import android.os.Looper;
import android.media.RingtoneManager;
import android.content.Context;
import android.content.BroadcastReceiver;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import java.util.function.Function;

public final class CallNotifications {
    private static final String CHANNEL = "messages";
    private static final String CALL_CHANNEL = "incoming_calls";
    private static final String MISSED_CALL_CHANNEL = "missed_calls";
    static final String ACTION_OPEN = "io.github.ri0n.matterleast.OPEN_NOTIFICATION";
    private static final int NOTIFICATION_ID = 1;
    private static native void nativeOpened(String token);
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static Ringtone foregroundRingtone;
    private static final Runnable STOP_FOREGROUND_RING = CallNotifications::stopForegroundRinging;

    private static void stopForegroundRinging() {
        MAIN.removeCallbacks(STOP_FOREGROUND_RING);
        if (foregroundRingtone != null) {
            foregroundRingtone.stop();
            foregroundRingtone = null;
        }
    }

    // Qt owns the live invitation and supplies its remaining lifetime.
    // Use the incoming-call channel's actual sound and native ring stream,
    // not a multimedia/music stream. A background notification owns its own
    // ringtone; Qt sends zero whenever it is no longer in the foreground.
    public static void setForegroundRinging(Context context, int remainingMs) {
        Context app = context == null ? null : context.getApplicationContext();
        MAIN.post(() -> {
            if (remainingMs <= 0 || app == null) {
                stopForegroundRinging();
                return;
            }
            ensureChannels(app);
            NotificationManager notifications = manager(app);
            AudioManager audio = app.getSystemService(AudioManager.class);
            NotificationChannel channel = notifications == null ? null
                    : notifications.getNotificationChannel(CALL_CHANNEL);
            // Do not try to bypass silent/vibrate or DND. In priority-only
            // DND the native notification path, not an in-app player, decides
            // which interruptions are permitted.
            if (channel == null || channel.getImportance() < NotificationManager.IMPORTANCE_DEFAULT
                    || channel.getSound() == null || audio == null
                    || audio.getRingerMode() != AudioManager.RINGER_MODE_NORMAL
                    || audio.getStreamVolume(AudioManager.STREAM_RING) == 0
                    || notifications.getCurrentInterruptionFilter() != NotificationManager.INTERRUPTION_FILTER_ALL) {
                stopForegroundRinging();
                android.util.Log.d("MatterLeast", "Foreground call ring suppressed by sound policy");
                return;
            }
            try {
                if (foregroundRingtone == null || !foregroundRingtone.isPlaying()) {
                    stopForegroundRinging();
                    foregroundRingtone = RingtoneManager.getRingtone(app, channel.getSound());
                    if (foregroundRingtone == null) {
                        android.util.Log.w("MatterLeast", "Foreground call ringtone unavailable");
                        return;
                    }
                    foregroundRingtone.setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_NOTIFICATION_RINGTONE)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
                    foregroundRingtone.setLooping(true);
                    foregroundRingtone.play();
                    android.util.Log.d("MatterLeast", "Foreground call ringtone started");
                }
                MAIN.removeCallbacks(STOP_FOREGROUND_RING);
                MAIN.postDelayed(STOP_FOREGROUND_RING, Math.min(remainingMs, 30000));
            } catch (RuntimeException failure) {
                stopForegroundRinging();
                android.util.Log.w("MatterLeast", "Foreground call ringtone failed: "
                        + failure.getClass().getSimpleName());
            }
        });
    }

    static void dispatchNotificationAction(String token) {
        try {
            nativeOpened(token);
        } catch (UnsatisfiedLinkError notReady) {
            // No Qt runtime means no authenticated process-local call.
        }
    }

    private static NotificationManager manager(Context context) {
        return context.getSystemService(NotificationManager.class);
    }

    static void ensureChannels(Context context) {
        if (context == null)
            return;
        NotificationManager notifications = manager(context);
        if (notifications == null)
            return;
        NotificationChannel channel = new NotificationChannel(
                CHANNEL, "Messages", NotificationManager.IMPORTANCE_DEFAULT);
        channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        notifications.createNotificationChannel(channel);
        NotificationChannel calls = new NotificationChannel(CALL_CHANNEL, "Incoming calls",
                NotificationManager.IMPORTANCE_HIGH);
        calls.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        calls.setSound(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE),
                new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_NOTIFICATION_RINGTONE).build());
        notifications.createNotificationChannel(calls);
        NotificationChannel missed = new NotificationChannel(MISSED_CALL_CHANNEL, "Missed calls",
                NotificationManager.IMPORTANCE_LOW);
        missed.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        missed.setSound(null, null);
        notifications.createNotificationChannel(missed);
    }

    public static void initializeNotifications(Context context) {
        ensureChannels(context);
        NotificationManager notifications = manager(context);
        if (notifications == null) return;
        // Remove only old process-local notification entries. Preserve a
        // verified cold invitation and its existing Telecom Connection.
        for (android.service.notification.StatusBarNotification entry : notifications.getActiveNotifications()) {
            if (entry.getId() == NOTIFICATION_ID && entry.getTag() != null
                    && !CallsConnectionService.isCold(entry.getTag()))
                notifications.cancel(entry.getTag(), entry.getId());
        }
    }

    // A decline is a private broadcast, not a notification-to-Activity trampoline.
    // Without the live Qt process the token has no authority.
    public static final class DeclineReceiver extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (!ACTION_OPEN.equals(intent.getAction()) || intent.getData() == null)
                return;
            String token = intent.getData().getSchemeSpecificPart();
            if (token == null || !token.matches("[0-9a-fA-F-]{36}:decline"))
                return;
            cancelNotification(context, token.substring(0, 36));
            try {
                nativeOpened(token);
            } catch (UnsatisfiedLinkError notReady) {
                // Process-local token from a previous runtime; no server action.
            }
        }
    }

    static PendingIntent notificationIntent(Context context, String token, String action) {
        PendingIntent cold = CallsConnectionService.coldIntent(token, action);
        if (cold != null) return cold;
        if ("decline".equals(action)) {
            Intent reject = new Intent(context, DeclineReceiver.class)
                    .setAction(ACTION_OPEN)
                    .setData(Uri.parse("matterleast-notification:" + token + ":decline"));
            return PendingIntent.getBroadcast(context, 0, reject,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        }
        Intent open = new Intent().setClassName(context, "io.github.ri0n.matterleast.MatterLeastActivity")
                .setAction(ACTION_OPEN)
                .setData(Uri.parse("matterleast-notification:" + token + (action.isEmpty() ? "" : ":" + action)))
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(context, 0, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
    }

    public static boolean postNotification(Context context, String token, String title, String body, int callTimeoutMs) {
        return postNotification(context, token, NOTIFICATION_ID, title, body, callTimeoutMs,
                action -> notificationIntent(context, token, action));
    }

    static boolean postNotification(Context context, String tag, int id, String title, String body,
                                    int callTimeoutMs, Function<String, PendingIntent> actions) {
        boolean call = callTimeoutMs > 0;
        boolean missed = callTimeoutMs < 0;
        if (context == null)
            return false;
        NotificationManager notifications = manager(context);
        if (notifications == null)
            return false;
        boolean admittedCall = call && CallsConnectionService.isAdmittedIncoming(tag);
        boolean callStyle = admittedCall && Build.VERSION.SDK_INT >= 31;
        // Android exempts admitted self-managed CallStyle notifications from
        // POST_NOTIFICATIONS. The OS still enforces channel/ringer settings.
        if (!(callStyle && Build.VERSION.SDK_INT >= 33) && (!notifications.areNotificationsEnabled()
                || (Build.VERSION.SDK_INT >= 33
                    && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                       != PackageManager.PERMISSION_GRANTED))) {
            if (call) android.util.Log.w("MatterLeast", "Incoming call: notification permission unavailable");
            return false;
        }
        String channelId = call ? CALL_CHANNEL : missed ? MISSED_CALL_CHANNEL : CHANNEL;
        NotificationChannel channel = notifications.getNotificationChannel(channelId);
        if (channel == null || channel.getImportance() == NotificationManager.IMPORTANCE_NONE) {
            if (call) android.util.Log.w("MatterLeast", "Incoming call: notification channel unavailable or blocked");
            return false;
        }
        if (call)
            android.util.Log.i("MatterLeast", "Incoming call channel: importance=" + channel.getImportance()
                    + " sound=" + (channel.getSound() != null) + " callStyle=" + callStyle);

        PendingIntent tap = actions.apply("");
        Notification.Builder builder = new Notification.Builder(context, channelId)
                .setSmallIcon(call ? android.R.drawable.sym_call_incoming
                        : missed ? android.R.drawable.sym_call_missed : android.R.drawable.stat_notify_chat)
                .setContentTitle(title)
                .setContentText(body)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(call ? Notification.CATEGORY_CALL
                        : missed ? Notification.CATEGORY_MISSED_CALL : Notification.CATEGORY_MESSAGE)
                .setContentIntent(tap)
                .setAutoCancel(true);
        if (call) {
            PendingIntent decline = actions.apply("decline");
            PendingIntent accept = actions.apply("accept");
            builder.setTimeoutAfter(callTimeoutMs).setOnlyAlertOnce(true);
            if (admittedCall) {
                // CallStyle needs a full-screen intent outside a foreground
                // service. Android 14+ decides whether to launch it or show
                // the heads-up notification when special access is denied.
                Intent screen = new Intent(context, IncomingCallActivity.class)
                        .setData(Uri.parse("matterleast-incoming:" + tag))
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                builder.setFullScreenIntent(PendingIntent.getActivity(context, 0, screen,
                        PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT), true);
            }
            if (callStyle) {
                builder.setStyle(Notification.CallStyle.forIncomingCall(
                        new Person.Builder().setName(body.isEmpty() ? title : body).build(), decline, accept));
            } else {
                builder.addAction(new Notification.Action.Builder(null, "Decline", decline).build());
                builder.addAction(new Notification.Action.Builder(null, "Accept", accept).build());
            }
        } else {
            builder.setStyle(new Notification.BigTextStyle().bigText(body));
        }
        Notification notification = builder.build();
        // Let Android ring until the invitation is removed or its timeout
        // expires. No second player, background audio service or DND bypass.
        if (call) notification.flags |= Notification.FLAG_INSISTENT;
        try {
            notifications.notify(tag, id, notification);
            if (call) android.util.Log.i("MatterLeast", "Incoming call notification posted");
            return true;
        } catch (SecurityException | IllegalArgumentException rejected) {
            // Platform rejection must leave the invitation available in Qt.
            if (call) android.util.Log.w("MatterLeast", "Incoming call notification rejected by Android: "
                    + rejected.getClass().getSimpleName());
            return false;
        }
    }

    public static void cancelNotification(Context context, String token) {
        if (context != null && manager(context) != null)
            manager(context).cancel(token, NOTIFICATION_ID);
    }

    public static void requestFullScreenPermission(Context context) {
        if (!(context instanceof Activity)) return;
        if (Build.VERSION.SDK_INT >= 34) {
            try {
                context.startActivity(new Intent(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT,
                        Uri.parse("package:" + context.getPackageName())));
                return;
            } catch (RuntimeException ignored) {}
        }
        context.startActivity(new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                .putExtra(Settings.EXTRA_APP_PACKAGE, context.getPackageName()));
    }

    public static void requestNotificationPermission(Context context) {
        if (!(context instanceof Activity))
            return;
        Activity activity = (Activity) context;
        SharedPreferences permissionState = activity.getSharedPreferences("notification_ui", Context.MODE_PRIVATE);
        if (Build.VERSION.SDK_INT >= 33
                && activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                   != PackageManager.PERMISSION_GRANTED
                && (!permissionState.getBoolean("requested", false)
                    || activity.shouldShowRequestPermissionRationale(Manifest.permission.POST_NOTIFICATIONS))) {
            permissionState.edit().putBoolean("requested", true).apply();
            activity.requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 410);
            return;
        }
        // If the OS no longer offers a prompt, the same control still
        // allows the user to enable delivery in system settings.
        activity.startActivity(new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                .putExtra(Settings.EXTRA_APP_PACKAGE, activity.getPackageName()));
    }

}
