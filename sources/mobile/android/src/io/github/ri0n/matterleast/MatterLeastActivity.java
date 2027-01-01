// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.database.Cursor;
import org.json.JSONArray;
import android.content.UriPermission;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Bundle;
import android.os.PowerManager;
import android.view.View;
import android.view.Window;
import android.view.WindowInsetsController;
import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import android.graphics.Rect;
import android.graphics.drawable.ColorDrawable;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
import android.provider.Settings;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.webkit.MimeTypeMap;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.File;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.io.OutputStream;
import java.io.IOException;
import java.util.Locale;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import org.qtproject.qt.android.bindings.QtActivity;

public class MatterLeastActivity extends QtActivity implements CallsConnectionService.CallScreenObserver {
    private static final int SIGN_IN_REQUEST = 412;
    private static final int DOWNLOAD_FOLDER_REQUEST = 411;
    private static final String DOWNLOAD_PREFS = "download_folder";
    private static final String DOWNLOAD_URI = "uri";
    private boolean mediaImmersive = false;
    private boolean callScreenAwake = false;
    private boolean resumed = false;
    private PowerManager.WakeLock callProximityLock;
    private Integer navigationColor;
    private Integer statusColor;
    private boolean darkBars = true;
    private View keyboardWindow;
    private ViewTreeObserver.OnPreDrawListener keyboardObserver;
    private int lastKeyboardTop = Integer.MIN_VALUE;
    private final int[] keyboardWindowLocation = new int[2];
    private final Set<WindowInsetsAnimation> imeAnimations = new HashSet<>();
    private static native void nativeKeyboardTopChanged(int pixels);

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        // Qt may finish setting up the activity after onCreate returns.
        applySystemBarTheme();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) {
            applySystemBarTheme();
            if (mediaImmersive)
                applyMediaImmersive();
        }
    }

    // Follow the explicit application palette, independently of Android's theme.
    // Android 9/10 require the legacy UI flags. The deprecated navigation
    // bar color still affects three-button navigation on Android 15, while
    // gesture navigation uses the background behind the transparent bar.
    @SuppressWarnings("deprecation")
    private void applySystemBarTheme() {
        Window window = getWindow();
        if (window == null) return;
        int background = navigationColor != null ? navigationColor : getColor(R.color.matterleast_icon_background);
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        window.clearFlags(WindowManager.LayoutParams.FLAG_TRANSLUCENT_NAVIGATION);
        window.setBackgroundDrawable(new ColorDrawable(background));
        window.setNavigationBarColor(background);
        if (statusColor != null)
            window.setStatusBarColor(statusColor);
        if (Build.VERSION.SDK_INT >= 29)
            window.setNavigationBarContrastEnforced(false);
        if (Build.VERSION.SDK_INT >= 30) {
            View decor = window.peekDecorView();
            WindowInsetsController controller = decor == null ? null : decor.getWindowInsetsController();
            if (controller != null) {
                int mask = WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS;
                controller.setSystemBarsAppearance(darkBars ? 0 : mask, mask);
            }
        } else {
            View decor = window.getDecorView();
            int mask = View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR | View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR;
            int flags = decor.getSystemUiVisibility();
            decor.setSystemUiVisibility(darkBars ? flags & ~mask : flags | mask);
        }
    }

    public static void setSystemBarTheme(Context context, int navigation, int status, boolean dark) {
        if (!(context instanceof MatterLeastActivity))
            return;
        MatterLeastActivity activity = (MatterLeastActivity) context;
        activity.navigationColor = navigation;
        activity.statusColor = status;
        activity.darkBars = dark;
        activity.applySystemBarTheme();
    }

    // Window-scoped only: no wake lock, no turning on a locked screen.
    // A queued Qt request must not retain the flag on a paused Activity.
    public static void setCallScreenAwake(Context context, boolean enabled) {
        if (!(context instanceof MatterLeastActivity))
            return;
        MatterLeastActivity activity = (MatterLeastActivity) context;
        activity.callScreenAwake = enabled;
        activity.updateCallScreenPolicy();
    }

    @Override
    public void updateCallScreenPolicy() {
        final boolean visibleCall = resumed && callScreenAwake;
        Window window = getWindow();
        if (window != null) {
            if (visibleCall)
                window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            else
                window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
        // Android handles display blanking and touch rejection. Never acquire
        // a proximity lock for an unknown route, speaker or external headset.
        if (!visibleCall || !CallsConnectionService.isActiveEarpieceCall()) {
            releaseCallProximityLock();
            return;
        }
        if (callProximityLock == null) {
            PowerManager power = getSystemService(PowerManager.class);
            if (power == null || !power.isWakeLockLevelSupported(PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK))
                return;
            callProximityLock = power.newWakeLock(PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK,
                    "MatterLeast:CallProximity");
            callProximityLock.setReferenceCounted(false);
        }
        if (!callProximityLock.isHeld()) {
            try {
                callProximityLock.acquire();
            } catch (RuntimeException failed) {
                android.util.Log.w("MatterLeast", "Call proximity lock unavailable", failed);
                callProximityLock = null;
            }
        }
    }

    private void releaseCallProximityLock() {
        // Immediate release on routing/lifecycle changes; do not keep the
        // screen blank waiting for a distant sensor after the call ends.
        if (callProximityLock != null && callProximityLock.isHeld())
            callProximityLock.release();
    }

    @Override
    public void onResume() {
        super.onResume();
        resumed = true;
        CallsConnectionService.observeCallScreen(this);
        updateCallScreenPolicy();
    }

    @Override
    public void onPause() {
        resumed = false;
        CallsConnectionService.stopObservingCallScreen(this);
        updateCallScreenPolicy();
        super.onPause();
    }

    // Only the video presentation requests immersive mode. Revealed bars
    // are transient and Android handles the edge gesture and timeout.
    public static void setMediaImmersive(Context context, boolean enabled) {
        if (!(context instanceof MatterLeastActivity))
            return;
        MatterLeastActivity activity = (MatterLeastActivity) context;
        activity.mediaImmersive = enabled;
        activity.applyMediaImmersive();
    }

    @SuppressWarnings("deprecation")
    private void applyMediaImmersive() {
        Window window = getWindow();
        if (window == null) return;
        if (Build.VERSION.SDK_INT >= 30) {
            View decor = window.peekDecorView();
            WindowInsetsController controller = decor == null ? null : decor.getWindowInsetsController();
            if (controller == null) return;
            if (mediaImmersive) {
                controller.setSystemBarsBehavior(
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            } else {
                controller.show(WindowInsets.Type.systemBars());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_DEFAULT);
            }
        } else {
            View decor = window.getDecorView();
            int flags = View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY;
            int current = decor.getSystemUiVisibility();
            decor.setSystemUiVisibility(mediaImmersive ? current | flags : current & ~flags);
        }
    }

    // Qt's own insets listener must remain installed: it owns IME visibility
    // and the input connection. Observe the actual Qt window without consuming
    // insets or changing the platform's resize policy.
    public static void observeKeyboard(Context context, View view) {
        if (!(context instanceof MatterLeastActivity) || view == null)
            return;
        MatterLeastActivity activity = (MatterLeastActivity) context;
        activity.removeKeyboardObserver();
        activity.keyboardWindow = view;
        activity.lastKeyboardTop = Integer.MIN_VALUE;
        activity.keyboardObserver = () -> {
            activity.reportKeyboardTop();
            return true;
        };
        view.getViewTreeObserver().addOnPreDrawListener(activity.keyboardObserver);
        if (Build.VERSION.SDK_INT >= 30)
            activity.observeKeyboardAnimation(view);
        activity.reportKeyboardTop();
    }

    // Qt installs its own animation callback on the decor view while
    // showing the IME. Install ours on the child QtWindow, not the decor,
    // so we do not replace Qt's cursor/input connection handling.
    @android.annotation.TargetApi(30)
    private void observeKeyboardAnimation(View view) {
        view.setWindowInsetsAnimationCallback(new WindowInsetsAnimation.Callback(
                WindowInsetsAnimation.Callback.DISPATCH_MODE_CONTINUE_ON_SUBTREE) {
            @Override
            public void onPrepare(WindowInsetsAnimation animation) {
                if ((animation.getTypeMask() & WindowInsets.Type.ime()) != 0)
                    imeAnimations.add(animation);
            }

            @Override
            public WindowInsets onProgress(WindowInsets insets,
                                            List<WindowInsetsAnimation> runningAnimations) {
                if (!imeAnimations.isEmpty()) {
                    // Visibility and root insets may already describe the
                    // end state. Use interpolated IME geometry, including
                    // the closing animation, until Android finishes it.
                    reportAnimatedKeyboardTop(insets.getInsets(WindowInsets.Type.ime()).bottom);
                }
                return insets;
            }

            @Override
            public void onEnd(WindowInsetsAnimation animation) {
                if (imeAnimations.remove(animation) && imeAnimations.isEmpty())
                    reportKeyboardTop();
            }
        });
    }

    @android.annotation.TargetApi(30)
    private void reportAnimatedKeyboardTop(int bottomInset) {
        View view = keyboardWindow;
        if (view == null || !view.isAttachedToWindow() || view.getHeight() <= 0)
            return;
        if (bottomInset <= 0) {
            publishKeyboardTop(-1);
            return;
        }
        view.getLocationOnScreen(keyboardWindowLocation);
        Rect bounds = getWindowManager().getCurrentWindowMetrics().getBounds();
        publishKeyboardTop(Math.max(0, bounds.bottom - bottomInset - keyboardWindowLocation[1]));
    }

    private void removeKeyboardObserver() {
        if (keyboardWindow != null && Build.VERSION.SDK_INT >= 30)
            keyboardWindow.setWindowInsetsAnimationCallback(null);
        imeAnimations.clear();
        if (keyboardWindow != null && keyboardObserver != null) {
            ViewTreeObserver observer = keyboardWindow.getViewTreeObserver();
            if (observer.isAlive())
                observer.removeOnPreDrawListener(keyboardObserver);
        }
        keyboardWindow = null;
        keyboardObserver = null;
    }

    private void reportKeyboardTop() {
        View view = keyboardWindow;
        if (view == null || !view.isAttachedToWindow() || view.getHeight() <= 0
                || !imeAnimations.isEmpty())
            return;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsets insets = view.getRootWindowInsets();
            if (insets != null)
                reportAnimatedKeyboardTop(insets.isVisible(WindowInsets.Type.ime())
                    ? insets.getInsets(WindowInsets.Type.ime()).bottom : 0);
        } else {
            // On API 28/29 the visible display frame already excludes the
            // keyboard. The Qt layout subtracts only its remaining overlap.
            Rect visible = new Rect();
            view.getWindowVisibleDisplayFrame(visible);
            view.getLocationOnScreen(keyboardWindowLocation);
            publishKeyboardTop(visible.isEmpty() ? -1
                : Math.max(0, visible.bottom - keyboardWindowLocation[1]));
        }
    }

    private void publishKeyboardTop(int top) {
        if (lastKeyboardTop != top) {
            lastKeyboardTop = top;
            nativeKeyboardTopChanged(top);
        }
    }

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

    // A collection URI is the stable index namespace for the default
    // destination. Each saved item has its own MediaStore row URI.
    private static Uri defaultDownloadsCollection() {
        return Build.VERSION.SDK_INT >= 29
                ? MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY) : null;
    }

    private static String defaultDownloadRelativePath() {
        return Environment.DIRECTORY_DOWNLOADS + "/Matterleast/";
    }

    private static boolean isDefaultDownloadDestination(String folder) {
        Uri collection = defaultDownloadsCollection();
        return collection != null && collection.toString().equals(folder);
    }

    public static String downloadDestination(Context context) {
        if (context == null)
            return "";
        String selected = selectedDownloadFolder(context);
        if (!selected.isEmpty())
            return selected;
        Uri collection = defaultDownloadsCollection();
        return collection == null ? "" : collection.toString();
    }

    public static String downloadFolderLabel(String value) {
        if (isDefaultDownloadDestination(value)) {
            String relative = defaultDownloadRelativePath();
            return relative.substring(0, relative.length() - 1);
        }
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

    // Explicitly prefer the installed Talk app without querying the full
    // installed-package list. If it cannot handle this URI, Qt opens it normally.
    public static boolean openKTalkMeeting(Context context, String value) {
        if (context == null)
            return false;
        try {
            Uri uri = Uri.parse(value);
            Intent intent = new Intent(Intent.ACTION_VIEW, uri)
                    .addCategory(Intent.CATEGORY_BROWSABLE)
                    .setPackage("ru.kontur.talk");
            if (!(context instanceof Activity))
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            context.startActivity(intent);
            android.util.Log.d("MatterLeast", "KTalk meeting opened in app");
            return true;
        } catch (android.content.ActivityNotFoundException | SecurityException unavailable) {
            android.util.Log.d("MatterLeast", "KTalk app cannot handle meeting URL; using system handler");
            return false;
        }
    }

    // AndroidX Auth Tab wire format. A browser without Auth Tab support
    // treats the null Custom Tabs session as a normal browser launch.
    public static boolean openSignIn(Context context, String address) {
        if (!(context instanceof Activity)) return false;
        Uri uri = Uri.parse(address);
        if (!"https".equals(uri.getScheme()) || uri.getHost() == null) return false;
        Activity activity = (Activity) context;
        Intent intent = new Intent(Intent.ACTION_VIEW, uri);
        Bundle extras = new Bundle();
        extras.putBinder("android.support.customtabs.extra.SESSION", null);
        extras.putBoolean("androidx.browser.auth.extra.LAUNCH_AUTH_TAB", true);
        extras.putString("androidx.browser.auth.extra.REDIRECT_SCHEME", "mattermost");
        intent.putExtras(extras);
        try {
            activity.startActivityForResult(intent, SIGN_IN_REQUEST);
            return true;
        } catch (android.content.ActivityNotFoundException | SecurityException unavailable) {
            return false;
        }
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
        if (request == SIGN_IN_REQUEST) {
            // A Custom Tab can return RESULT_CANCELED before its ACTION_VIEW.
            // Keep the pending attempt until explicit cancellation or timeout.
            Uri uri = data == null ? null : data.getData();
            if (result == RESULT_OK && uri != null && "mattermost".equals(uri.getScheme()))
                super.onNewIntent(new Intent(Intent.ACTION_VIEW, uri));
            return;
        }
        super.onActivityResult(request, result, data);
        if (CallsWebView.screenConsentResult(this, request, result, data)) return;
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

    // The worker receives a platform destination, never a server URL.
    // Both MediaStore insert and SAF createDocument create new files rather
    // than truncating existing names.
    private static String digestHex(byte[] digest) {
        StringBuilder hex = new StringBuilder(digest.length * 2);
        for (byte value : digest)
            hex.append(String.format(Locale.ROOT, "%02x", value & 0xff));
        return hex.toString();
    }

    // Never dereference a server URL or a document outside the currently
    // granted tree. The URI itself is a provider identity, not a local path.
    private static Uri grantedDownload(Context context, String folder, String value) {
        if (context == null || folder.isEmpty() || !folder.equals(downloadDestination(context)))
            return null;
        if (isDefaultDownloadDestination(folder))
            return ownedDownload(context, value);
        try {
            Uri tree = Uri.parse(folder);
            Uri document = Uri.parse(value);
            if (!"content".equals(document.getScheme())
                    || !tree.getAuthority().equals(document.getAuthority())
                    || !DocumentsContract.isDocumentUri(context, document)
                    || !DocumentsContract.getTreeDocumentId(tree)
                        .equals(DocumentsContract.getTreeDocumentId(document)))
                return null;
            return document;
        } catch (RuntimeException invalid) {
            return null;
        }
    }

    // Only admit individual, completed rows owned by this installation in
    // the default download folder. Never request access to other apps' files.
    private static Uri ownedDownload(Context context, String value) {
        if (Build.VERSION.SDK_INT < 29)
            return null;
        try {
            Uri collection = defaultDownloadsCollection();
            Uri row = Uri.parse(value);
            long id = ContentUris.parseId(row);
            if (id < 0 || !ContentUris.withAppendedId(collection, id).equals(row))
                return null;
            try (Cursor cursor = context.getContentResolver().query(row,
                    new String[]{MediaStore.MediaColumns.OWNER_PACKAGE_NAME,
                            MediaStore.MediaColumns.RELATIVE_PATH, MediaStore.MediaColumns.IS_PENDING},
                    null, null, null)) {
                if (cursor == null || !cursor.moveToFirst()
                        || !context.getPackageName().equals(cursor.getString(0))
                        || !defaultDownloadRelativePath().equals(cursor.getString(1))
                        || cursor.getInt(2) != 0)
                    return null;
                return row;
            }
        } catch (RuntimeException unavailable) {
            return null;
        }
    }

    // Listing is read-only and can revisit an indexed destination. It never
    // extends the current grant or changes which folder can be written/opened.
    private static boolean canListDownloads(Context context, Uri folder, boolean mediaStore) {
        if (mediaStore)
            return Build.VERSION.SDK_INT >= 29 && MediaStore.getExternalVolumeNames(context)
                    .contains(MediaStore.VOLUME_EXTERNAL_PRIMARY);
        if (!ContentResolver.SCHEME_CONTENT.equals(folder.getScheme()) || !DocumentsContract.isTreeUri(folder))
            return false;
        for (UriPermission grant : context.getContentResolver().getPersistedUriPermissions())
            if (grant.isReadPermission() && folder.equals(grant.getUri()))
                return true;
        return false;
    }

    private static boolean completeDownloadListing(Cursor cursor, int count) {
        Bundle extras = cursor.getExtras();
        return !(extras.containsKey(DocumentsContract.EXTRA_LOADING)
                        && extras.getBoolean(DocumentsContract.EXTRA_LOADING, true))
                && !extras.containsKey(DocumentsContract.EXTRA_ERROR)
                && (!extras.containsKey(ContentResolver.EXTRA_TOTAL_COUNT)
                        || extras.getInt(ContentResolver.EXTRA_TOTAL_COUNT, -1) == count);
    }

    // Only return indexed URIs. A large SAF directory can also contain
    // unrelated files, whose names and IDs must not accumulate in memory.
    public static String listDownloadDocuments(Context context, String folder, String indexed) {
        if (context == null || folder.isEmpty())
            return "";
        try {
            final Uri root = Uri.parse(folder);
            final boolean mediaStore = isDefaultDownloadDestination(folder);
            if (!canListDownloads(context, root, mediaStore))
                return "";
            final Uri children = mediaStore ? root : DocumentsContract.buildChildDocumentsUriUsingTree(
                    root, DocumentsContract.getTreeDocumentId(root));
            final String column = mediaStore ? MediaStore.MediaColumns._ID
                    : DocumentsContract.Document.COLUMN_DOCUMENT_ID;
            final String selection = mediaStore ? MediaStore.MediaColumns.OWNER_PACKAGE_NAME + "=? AND "
                    + MediaStore.MediaColumns.RELATIVE_PATH + "=? AND "
                    + MediaStore.MediaColumns.IS_PENDING + "=0" : null;
            final String[] args = mediaStore
                    ? new String[]{context.getPackageName(), defaultDownloadRelativePath()} : null;
            JSONArray requested = new JSONArray(indexed);
            Set<String> remaining = new HashSet<>();
            for (int i = 0; i < requested.length(); ++i)
                remaining.add(requested.getString(i));
            JSONArray result = new JSONArray();
            try (Cursor cursor = context.getContentResolver().query(
                    children, new String[]{column}, selection, args, null)) {
                if (cursor == null)
                    return "";
                int count = cursor.getCount();
                if (!completeDownloadListing(cursor, count))
                    return "";
                int id = cursor.getColumnIndexOrThrow(column);
                int rows = 0;
                while (cursor.moveToNext()) {
                    if (cursor.isNull(id))
                        return "";
                    Uri document;
                    if (mediaStore) {
                        if (cursor.getType(id) != Cursor.FIELD_TYPE_INTEGER)
                            return "";
                        long row = cursor.getLong(id);
                        if (row <= 0)
                            return "";
                        document = ContentUris.withAppendedId(root, row);
                    } else {
                        String documentId = cursor.getString(id);
                        if (documentId == null || documentId.isEmpty())
                            return "";
                        document = DocumentsContract.buildDocumentUriUsingTree(root, documentId);
                    }
                    if (remaining.remove(document.toString()))
                        result.put(document.toString());
                    ++rows;
                }
                if (rows != count || cursor.getCount() != count || !completeDownloadListing(cursor, count))
                    return "";
            }
            return canListDownloads(context, root, mediaStore) ? result.toString() : "";
        } catch (RuntimeException | org.json.JSONException unavailable) {
            return "";
        }
    }

    public static String exportDownload(Context context, String folder, String path, String name,
                                        long expectedSize) {
        if (context == null || folder.isEmpty() || expectedSize < 0
                || !folder.equals(downloadDestination(context)))
            return "";
        ContentResolver resolver = context.getContentResolver();
        Uri document = null;
        final boolean mediaStore = isDefaultDownloadDestination(folder);
        try (FileInputStream input = new FileInputStream(path)) {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long size = 0;
            int dot = name.lastIndexOf('.');
            String extension = dot >= 0 ? name.substring(dot + 1).toLowerCase(Locale.ROOT) : "";
            String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
            if (mime == null)
                mime = "application/octet-stream";
            Uri tree = Uri.parse(folder);
            if (mediaStore) {
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
                values.put(MediaStore.MediaColumns.MIME_TYPE, mime);
                values.put(MediaStore.MediaColumns.RELATIVE_PATH, defaultDownloadRelativePath());
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                // Insert a new row: MediaProvider disambiguates collisions,
                // including files not visible to this app under scoped storage.
                document = resolver.insert(defaultDownloadsCollection(), values);
            } else {
                Uri parent = DocumentsContract.buildDocumentUriUsingTree(tree,
                        DocumentsContract.getTreeDocumentId(tree));
                document = DocumentsContract.createDocument(resolver, parent, mime, name);
            }
            if (document == null)
                return "";
            try (OutputStream output = resolver.openOutputStream(document, "w")) {
                if (output == null)
                    throw new IOException("No document stream");
                byte[] buffer = new byte[256 * 1024];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    if (count > expectedSize - size)
                        throw new IOException("Unexpected attachment size");
                    output.write(buffer, 0, count);
                    digest.update(buffer, 0, count);
                    size += count;
                }
            }
            if (size != expectedSize)
                throw new IOException("Unexpected attachment size");
            Uri identity;
            if (mediaStore) {
                // Resolve the final identity before publication so failures
                // after publication cannot accidentally delete a completed row.
                identity = ContentUris.withAppendedId(defaultDownloadsCollection(), ContentUris.parseId(document));
                ContentValues published = new ContentValues();
                published.put(MediaStore.MediaColumns.IS_PENDING, 0);
                if (resolver.update(document, published, null, null) != 1)
                    throw new IOException("Cannot publish downloaded file");
            } else {
                identity = DocumentsContract.buildDocumentUriUsingTree(tree,
                        DocumentsContract.getDocumentId(document));
            }
            return identity.toString() + "\n" + digestHex(digest.digest()) + "\n" + size;
        } catch (IOException | NoSuchAlgorithmException | RuntimeException failed) {
            if (document != null) {
                try {
                    if (mediaStore)
                        resolver.delete(document, null, null);
                    else
                        DocumentsContract.deleteDocument(resolver, document);
                } catch (Exception ignored) {
                    // A remote provider may refuse cleanup after losing access.
                }
            }
            android.util.Log.w("MatterLeast", "Could not export attachment to selected download folder", failed);
            return "";
        }
    }

    // A provider may not supply reliable size or modification metadata.
    // Verify the actual stream before handing the private copy to a viewer.
    public static boolean restoreDownload(Context context, String folder, String value,
                                          String path, long expectedSize, String expectedDigest) {
        Uri document = grantedDownload(context, folder, value);
        if (document == null || expectedSize < 0 || expectedDigest.length() != 64)
            return false;
        File target = new File(path);
        boolean complete = false;
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            long size = 0;
            try (InputStream input = context.getContentResolver().openInputStream(document);
                 FileOutputStream output = new FileOutputStream(target)) {
                if (input == null)
                    throw new IOException("No document stream");
                byte[] buffer = new byte[256 * 1024];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    if (count > expectedSize - size)
                        throw new IOException("Unexpected document size");
                    output.write(buffer, 0, count);
                    digest.update(buffer, 0, count);
                    size += count;
                }
            }
            complete = size == expectedSize && expectedDigest.equals(digestHex(digest.digest()));
            return complete;
        } catch (IOException | NoSuchAlgorithmException | RuntimeException failed) {
            return false;
        } finally {
            if (!complete)
                target.delete();
        }
    }

    public static boolean openDownload(Context context, String folder, String value) {
        Uri document = grantedDownload(context, folder, value);
        if (document == null)
            return false;
        try {
            String mime = context.getContentResolver().getType(document);
            Intent intent = new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(document, mime == null ? "application/octet-stream" : mime)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            if (!(context instanceof Activity))
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            context.startActivity(intent);
            return true;
        } catch (RuntimeException unavailable) {
            return false;
        }
    }

    @Override
    public void onDestroy() {
        resumed = false;
        callScreenAwake = false;
        CallsConnectionService.stopObservingCallScreen(this);
        updateCallScreenPolicy();
        callProximityLock = null;
        removeKeyboardObserver();
        CallsWebView.activityDestroyed(this);
        super.onDestroy();
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if ("io.github.ri0n.matterleast.OPEN_PUSH".equals(intent.getAction())) {
            setIntent(intent);
            CallNotifications.dispatchNotificationAction("push");
            return;
        }
        if (!CallNotifications.ACTION_OPEN.equals(intent.getAction()) || intent.getData() == null)
            return;
        String token = intent.getData().getSchemeSpecificPart();
        // No persisted navigation authority. A fresh process or unknown token
        // merely opens the app; it cannot open a server conversation.
        if (token != null && token.matches("[0-9a-fA-F-]{36}(:accept)?")) {
            CallNotifications.dispatchNotificationAction(token);
        }
    }
}
