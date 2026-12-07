// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Handler;
import android.os.Looper;
import android.view.ViewGroup;
import android.webkit.JavascriptInterface;
import android.webkit.PermissionRequest;
import org.json.JSONObject;

// UI-thread-only owner of the one active native WebView. No server account,
// HTTP or websocket access. Only local media commands/events cross JNI.
public final class CallsWebView {
    private static CallsWebView current;
    private final String token;
    private final RtcWebView web;
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean ready;
    private boolean loading;
    private boolean closed;
    private boolean disposed;
    private final java.util.ArrayList<String> queued = new java.util.ArrayList<>();
    private static native void nativeEvent(String token, String event);

    private CallsWebView(Activity activity, String token) {
        this.token = token;
        web = new RtcWebView(activity, false, request -> {
            // Qt obtains Android permissions first. Grant only the exact
            // requested capture resource from the trusted bundled origin.
            String[] resources = request.getResources();
            boolean audio = resources.length == 1
                    && PermissionRequest.RESOURCE_AUDIO_CAPTURE.equals(resources[0])
                    && activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                        == PackageManager.PERMISSION_GRANTED;
            boolean camera = resources.length == 1
                    && PermissionRequest.RESOURCE_VIDEO_CAPTURE.equals(resources[0])
                    && activity.hasWindowFocus()
                    && activity.checkSelfPermission(Manifest.permission.CAMERA)
                        == PackageManager.PERMISSION_GRANTED;
            if (audio || camera) request.grant(resources);
            else request.deny();
        }, request -> {}, this::pageReady, this::rendererFailed);
        web.setFocusable(false);
        web.setImportantForAccessibility(android.view.View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        web.setAlpha(0f);
        web.addJavascriptInterface(this, "CallsNative");
        activity.addContentView(web, new ViewGroup.LayoutParams(1, 1));
    }

    public static void open(Context context, String token, String command) {
        if (!(context instanceof Activity)) {
            error(token, "No active Android Activity");
            return;
        }
        if (current != null)
            current.close();
        try {
            current = new CallsWebView((Activity) context, token);
            current.queued.add(command);
            if (!CallsForegroundService.start(context, token)) {
                current.close();
                error(token, "Could not start call foreground service");
            }
        } catch (RuntimeException failure) {
            if (current != null && token.equals(current.token))
                current.close();
            error(token, "Could not create system WebView: " + failure);
        }
    }

    static void serviceReady(String token) {
        if (current != null && current.token.equals(token) && !current.closed && !current.loading) {
            current.loading = true;
            current.web.load();
        }
    }

    static void serviceFailed(String token, String reason) {
        if (current != null && current.token.equals(token)) {
            current.close();
            error(token, reason);
        }
    }

    public static void mediaConnected(String token) {
        CallsConnectionService.mediaConnected(token);
    }

    static void requestHangup(String token) {
        if (current != null && current.token.equals(token) && !current.closed)
            nativeEvent(token, "{\"type\":\"hangup\"}");
    }

    private static void error(String token, String message) {
        nativeEvent(token, "{\"type\":\"error\",\"value\":" + JSONObject.quote(message) + "}");
    }

    @JavascriptInterface
    public void post(String event) {
        // JS bridge runs on a WebView worker, not the Android UI thread.
        // C++ validates the per-call token and enqueues on the Qt owner.
        if (event != null)
            nativeEvent(token, event);
    }

    private void pageReady() {
        if (closed || ready) return;
        ready = true;
        for (String command : queued)
            evaluate(command);
        queued.clear();
    }

    private void evaluate(String command) {
        web.evaluateJavascript("callsCommand(" + JSONObject.quote(command) + ")", null);
    }

    public static void send(String token, String command) {
        if (current == null || !current.token.equals(token) || current.closed) return;
        if (current.ready)
            current.evaluate(command);
        else
            current.queued.add(command);
    }

    public static void close(String token) {
        if (current != null && current.token.equals(token))
            current.close();
    }

    private void rendererFailed(String reason) {
        if (!closed) {
            closed = true;
            if (current == this) current = null;
            CallsForegroundService.stop(web.getContext(), token);
            error(token, reason);
        }
        dispose();
    }

    private void close() {
        if (closed) return;
        closed = true;
        if (current == this) current = null;
        CallsForegroundService.stop(web.getContext(), token);
        queued.clear();
        web.removeJavascriptInterface("CallsNative");
        // Stop tracks/PC before destruction. Bound cleanup even if the
        // renderer no longer answers evaluateJavascript.
        if (ready) {
            web.evaluateJavascript("callsShutdown()", value -> dispose());
            main.postDelayed(this::dispose, 500);
        } else {
            dispose();
        }
    }

    private void dispose() {
        if (disposed) return;
        disposed = true;
        web.dispose();
    }

    static void activityDestroyed(Activity activity) {
        if (current != null && current.web.getContext() == activity)
            current.rendererFailed("Android Activity destroyed");
    }
}
