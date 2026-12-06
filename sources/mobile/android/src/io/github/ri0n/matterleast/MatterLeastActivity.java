// Copyright (c) 2026 Sergei Ilinykh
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
import android.media.RingtoneManager;
import android.content.Context;
import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.UriPermission;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.provider.DocumentsContract;
import android.webkit.MimeTypeMap;
import java.io.FileInputStream;
import java.io.OutputStream;
import java.io.IOException;
import java.util.Locale;
import org.qtproject.qt.android.bindings.QtActivity;

public class MatterLeastActivity extends QtActivity {
    private static final String CHANNEL = "messages";
    private static final String CALL_CHANNEL = "incoming_calls";
    private static final String ACTION_OPEN = "io.github.ri0n.matterleast.OPEN_NOTIFICATION";
    private static final int NOTIFICATION_ID = 1;
    private static native void nativeOpened(String token);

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
        NotificationChannel calls = new NotificationChannel(CALL_CHANNEL, "Incoming calls",
                NotificationManager.IMPORTANCE_HIGH);
        calls.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        calls.setSound(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE),
                new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_NOTIFICATION_RINGTONE).build());
        notifications.createNotificationChannel(calls);
        // A new Qt process cannot authenticate an old in-memory target.
        notifications.cancelAll();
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
        if ("decline".equals(action)) {
            Intent reject = new Intent(context, DeclineReceiver.class)
                    .setAction(ACTION_OPEN)
                    .setData(Uri.parse("matterleast-notification:" + token + ":decline"));
            return PendingIntent.getBroadcast(context, 0, reject,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        }
        Intent open = new Intent(context, MatterLeastActivity.class)
                .setAction(ACTION_OPEN)
                .setData(Uri.parse("matterleast-notification:" + token + (action.isEmpty() ? "" : ":" + action)))
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(context, 0, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
    }

    public static boolean postNotification(Context context, String token, String title, String body, int callTimeoutMs) {
        boolean call = callTimeoutMs > 0;
        if (context == null)
            return false;
        NotificationManager notifications = manager(context);
        if (notifications == null || !notifications.areNotificationsEnabled())
            return false;
        if (Build.VERSION.SDK_INT >= 33
                && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                   != PackageManager.PERMISSION_GRANTED)
            return false;
        String channelId = call ? CALL_CHANNEL : CHANNEL;
        NotificationChannel channel = notifications.getNotificationChannel(channelId);
        if (channel == null || channel.getImportance() == NotificationManager.IMPORTANCE_NONE)
            return false;

        PendingIntent tap = notificationIntent(context, token, "");
        Notification.Builder builder = new Notification.Builder(context, channelId)
                .setSmallIcon(call ? android.R.drawable.sym_call_incoming : android.R.drawable.stat_notify_chat)
                .setContentTitle(title)
                .setContentText(body)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setCategory(call ? Notification.CATEGORY_CALL : Notification.CATEGORY_MESSAGE)
                .setContentIntent(tap)
                .setAutoCancel(true);
        if (call) {
            PendingIntent decline = notificationIntent(context, token, "decline");
            PendingIntent accept = notificationIntent(context, token, "accept");
            builder.setTimeoutAfter(callTimeoutMs);
            if (Build.VERSION.SDK_INT >= 31) {
                Person caller = new Person.Builder().setName(body.isEmpty() ? title : body).build();
                builder.setStyle(Notification.CallStyle.forIncomingCall(caller, decline, accept));
            } else {
                builder.addAction(new Notification.Action.Builder(null, "Decline", decline).build());
                builder.addAction(new Notification.Action.Builder(null, "Accept", accept).build());
            }
        } else {
            builder.setStyle(new Notification.BigTextStyle().bigText(body));
        }
        Notification notification = builder.build();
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

    private static final int DOWNLOAD_FOLDER_REQUEST = 411;
    private static final String DOWNLOAD_PREFS = "download_folder";
    private static final String DOWNLOAD_URI = "uri";

    private static SharedPreferences downloadPreferences(Context context) {
        return context.getSharedPreferences(DOWNLOAD_PREFS, Context.MODE_PRIVATE);
    }

    public static String selectedDownloadFolder(Context context) {
        if (context == null)
            return "";
        String stored = downloadPreferences(context).getString(DOWNLOAD_URI, "");
        if (!stored.isEmpty()) {
            for (UriPermission grant : context.getContentResolver().getPersistedUriPermissions()) {
                if (grant.isWritePermission() && grant.getUri().toString().equals(stored))
                    return stored;
            }
        }
        return "";
    }

    public static String downloadFolderLabel(String value) {
        try {
            return DocumentsContract.getTreeDocumentId(Uri.parse(value));
        } catch (IllegalArgumentException invalid) {
            return "";
        }
    }

    private static void releaseDownloadFolder(Context context, String value) {
        if (value.isEmpty())
            return;
        try {
            Uri uri = Uri.parse(value);
            for (UriPermission grant : context.getContentResolver().getPersistedUriPermissions()) {
                if (!grant.getUri().equals(uri))
                    continue;
                int flags = (grant.isReadPermission() ? Intent.FLAG_GRANT_READ_URI_PERMISSION : 0)
                          | (grant.isWritePermission() ? Intent.FLAG_GRANT_WRITE_URI_PERMISSION : 0);
                context.getContentResolver().releasePersistableUriPermission(uri, flags);
                break;
            }
        } catch (SecurityException ignored) {
            // Access may already have been revoked by Android.
        }
    }

    public static void clearDownloadFolder(Context context) {
        if (context == null)
            return;
        SharedPreferences prefs = downloadPreferences(context);
        String previous = prefs.getString(DOWNLOAD_URI, "");
        if (prefs.edit().remove(DOWNLOAD_URI).commit())
            releaseDownloadFolder(context, previous);
    }

    public static void chooseDownloadFolder(Context context) {
        if (!(context instanceof Activity))
            return;
        Intent choose = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        String selected = selectedDownloadFolder(context);
        if (!selected.isEmpty())
            choose.putExtra(DocumentsContract.EXTRA_INITIAL_URI, Uri.parse(selected));
        try {
            ((Activity) context).startActivityForResult(choose, DOWNLOAD_FOLDER_REQUEST);
        } catch (RuntimeException unavailable) {
            android.util.Log.w("MatterLeast", "No document tree picker available", unavailable);
        }
    }

    @Override
    public void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != DOWNLOAD_FOLDER_REQUEST || result != RESULT_OK || data == null
                || data.getData() == null)
            return;
        Uri tree = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        if ((flags & Intent.FLAG_GRANT_WRITE_URI_PERMISSION) == 0 || !DocumentsContract.isTreeUri(tree))
            return;
        SharedPreferences prefs = downloadPreferences(this);
        String previous = prefs.getString(DOWNLOAD_URI, "");
        try {
            getContentResolver().takePersistableUriPermission(tree, flags);
            if (!prefs.edit().putString(DOWNLOAD_URI, tree.toString()).commit()) {
                if (!previous.equals(tree.toString()))
                    releaseDownloadFolder(this, tree.toString());
                return;
            }
            if (!previous.equals(tree.toString()))
                releaseDownloadFolder(this, previous);
        } catch (SecurityException denied) {
            // Keep the previous working destination.
            android.util.Log.w("MatterLeast", "Download folder permission was not granted");
        }
    }

    // The worker receives a previously selected tree, never a server URL.
    // createDocument creates a new document rather than truncating a duplicate
    // filename. The provider may disambiguate the display name.
    public static boolean exportDownload(Context context, String folder, String path, String name) {
        if (context == null || folder.isEmpty() || !folder.equals(selectedDownloadFolder(context)))
            return false;
        ContentResolver resolver = context.getContentResolver();
        Uri document = null;
        try (FileInputStream input = new FileInputStream(path)) {
            Uri tree = Uri.parse(folder);
            Uri parent = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree));
            int dot = name.lastIndexOf('.');
            String extension = dot >= 0 ? name.substring(dot + 1).toLowerCase(Locale.ROOT) : "";
            String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
            document = DocumentsContract.createDocument(resolver, parent,
                    mime == null ? "application/octet-stream" : mime, name);
            if (document == null)
                return false;
            try (OutputStream output = resolver.openOutputStream(document, "w")) {
                if (output == null)
                    throw new IOException("No document stream");
                byte[] buffer = new byte[256 * 1024];
                int count;
                while ((count = input.read(buffer)) != -1)
                    output.write(buffer, 0, count);
            }
            return true;
        } catch (IOException | RuntimeException failed) {
            if (document != null) {
                try {
                    DocumentsContract.deleteDocument(resolver, document);
                } catch (Exception ignored) {
                    // A remote provider may refuse cleanup after losing access.
                }
            }
            android.util.Log.w("MatterLeast", "Could not export attachment to selected download folder", failed);
            return false;
        }
    }

    @Override
    public void onDestroy() {
        CallsWebView.activityDestroyed(this);
        super.onDestroy();
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!ACTION_OPEN.equals(intent.getAction()) || intent.getData() == null)
            return;
        String token = intent.getData().getSchemeSpecificPart();
        // No persisted navigation authority. A fresh process or unknown token
        // merely opens the app; it cannot open a server conversation.
        if (token != null && token.matches("[0-9a-fA-F-]{36}(:accept)?")) {
            try {
                nativeOpened(token);
            } catch (UnsatisfiedLinkError notReady) {
                // Qt has not yet registered its process-local handler.
            }
        }
    }
}
