// Copyright (c) 2026 Sergei Ilinykh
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
import android.provider.Settings;
import org.qtproject.qt.android.bindings.QtActivity;

public class MatterLeastActivity extends QtActivity {
    private static final String CHANNEL = "messages";
    private static final String ACTION_OPEN = "io.github.ri0n.matterleast.OPEN_NOTIFICATION";
    private static final int NOTIFICATION_ID = 1;
    private static native void nativeOpened(String token);

    private static NotificationManager manager(Context context) {
        return context.getSystemService(NotificationManager.class);
    }

    public static void initializeNotifications(Context context) {
        if (context == null)
            return;
        NotificationManager notifications = manager(context);
        if (notifications == null)
            return;
        NotificationChannel channel = new NotificationChannel(
                CHANNEL, "Messages", NotificationManager.IMPORTANCE_DEFAULT);
        channel.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        notifications.createNotificationChannel(channel);
        // A new Qt process cannot authenticate an old in-memory target.
        notifications.cancelAll();
    }

    public static boolean postNotification(Context context, String token, String title, String body) {
        if (context == null)
            return false;
        NotificationManager notifications = manager(context);
        if (notifications == null || !notifications.areNotificationsEnabled())
            return false;
        if (Build.VERSION.SDK_INT >= 33
                && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                   != PackageManager.PERMISSION_GRANTED)
            return false;
        NotificationChannel channel = notifications.getNotificationChannel(CHANNEL);
        if (channel == null || channel.getImportance() == NotificationManager.IMPORTANCE_NONE)
            return false;

        Intent open = new Intent(context, MatterLeastActivity.class)
                .setAction(ACTION_OPEN)
                .setData(Uri.parse("matterleast-notification:" + token))
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        PendingIntent tap = PendingIntent.getActivity(context, 0, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        Notification notification = new Notification.Builder(context, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_chat)
                .setContentTitle(title)
                .setContentText(body)
                .setStyle(new Notification.BigTextStyle().bigText(body))
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(Notification.CATEGORY_MESSAGE)
                .setContentIntent(tap)
                .setAutoCancel(true)
                .build();
        try {
            notifications.notify(token, NOTIFICATION_ID, notification);
            return true;
        } catch (SecurityException denied) {
            // Permission can change between the check and notify().
            return false;
        }
    }

    public static void cancelNotification(Context context, String token) {
        if (context != null && manager(context) != null)
            manager(context).cancel(token, NOTIFICATION_ID);
    }

    public static void requestNotificationPermission(Context context) {
        if (!(context instanceof Activity))
            return;
        Activity activity = (Activity) context;
        SharedPreferences permissionState = activity.getSharedPreferences("notification_ui", MODE_PRIVATE);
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

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!ACTION_OPEN.equals(intent.getAction()) || intent.getData() == null)
            return;
        String token = intent.getData().getSchemeSpecificPart();
        // No persisted navigation authority. A fresh process or unknown token
        // merely opens the app; it cannot open a server conversation.
        if (token != null && token.length() == 36) {
            try {
                nativeOpened(token);
            } catch (UnsatisfiedLinkError notReady) {
                // Qt has not yet registered its process-local handler.
            }
        }
    }
}
