// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.media.projection.MediaProjectionManager;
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
    private static final int SCREEN_CONSENT_REQUEST = 412;
    private static CallsWebView consentOwner;
    private static String consentRequest;
    private String screenRequest;
    private boolean screenPublishing;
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

    // All permission and service state is owned by the Android main thread.
    // A cancelled request retains its consent identity until the result
    // arrives, so a late grant can never authorize a newer share.
    public static void requestScreen(String token, String request) {
        CallsWebView owner = current;
        if (owner == null || !owner.token.equals(token) || owner.closed) return;
        if (!owner.ready || consentOwner != null || owner.screenRequest != null
                || !(owner.web.getContext() instanceof Activity)) {
            owner.screenEvent(request, "Screen capture is not available");
            return;
        }
        Activity activity = (Activity) owner.web.getContext();
        if (!activity.hasWindowFocus()) {
            owner.screenEvent(request, "Return to the call before sharing your screen");
            return;
        }
        owner.screenRequest = request;
        consentOwner = owner;
        consentRequest = request;
        try {
            MediaProjectionManager manager = activity.getSystemService(MediaProjectionManager.class);
            activity.startActivityForResult(manager.createScreenCaptureIntent(), SCREEN_CONSENT_REQUEST);
        } catch (RuntimeException error) {
            consentOwner = null;
            consentRequest = null;
            owner.projectionEnded(request, "Could not request screen capture");
        }
    }

    static boolean screenConsentResult(Activity activity, int code, int result, Intent data) {
        if (code != SCREEN_CONSENT_REQUEST) return false;
        CallsWebView owner = consentOwner;
        String request = consentRequest;
        if (owner == null || owner.web.getContext() != activity) return true;
        consentOwner = null;
        consentRequest = null;
        if (owner != current || owner.closed || !request.equals(owner.screenRequest)) return true;
        if (result != Activity.RESULT_OK || data == null) {
            owner.projectionEnded(request, "");
        } else if (!ScreenProjectionService.start(activity, owner.token, request, result, data)) {
            owner.projectionEnded(request, "Could not start screen capture service");
        }
        return true;
    }

    static boolean ownsScreen(String token, String request) {
        return current != null && !current.closed && current.token.equals(token)
                && request.equals(current.screenRequest);
    }

    static void projectionReady(String token, String request) {
        if (ownsScreen(token, request))
            current.evaluateScreen("screenPrepare", request, false);
    }

    static void projectionStopped(String token, String request, String reason) {
        if (ownsScreen(token, request))
            current.projectionEnded(request, reason);
    }

    static boolean deliverScreenFrame(String token, String request, String sequence, String jpeg) {
        if (!ownsScreen(token, request) || !current.screenPublishing) return false;
        // The worker permits just one unacknowledged frame. The local
        // page receives only bounded JPEG data; never a file or remote URL.
        current.web.evaluateJavascript("callsScreenFrame(" + JSONObject.quote(request) + ","
                + JSONObject.quote(sequence) + "," + JSONObject.quote(jpeg) + ")", null);
        return true;
    }

    @JavascriptInterface
    public void screenFrameConsumed(String request, String sequence) {
        main.post(() -> {
            if (ownsScreen(token, request))
                ScreenProjectionService.frameConsumed(token, request, sequence);
        });
    }

    private void screenEvent(String request, String reason) {
        nativeEvent(token, "{\"type\":\"screen\",\"value\":{\"request\":"
                + JSONObject.quote(request) + ",\"stream\":\"\",\"error\":"
                + JSONObject.quote(reason) + "}}");
    }

    private void evaluateScreen(String command, String request, boolean enabled) {
        evaluate("{\"type\":" + JSONObject.quote(command) + ",\"value\":{\"request\":"
                + JSONObject.quote(request) + ",\"enabled\":" + enabled + "}}");
    }

    private void projectionEnded(String request, String reason) {
        if (!request.equals(screenRequest)) return;
        stopScreenInternal();
        screenEvent(request, reason);
    }

    public static void publishScreen(String token, boolean enabled) {
        if (current == null || !current.token.equals(token) || current.closed
                || current.screenRequest == null) return;
        current.screenPublishing = enabled;
        current.evaluateScreen("screenPublishing", current.screenRequest, enabled);
        ScreenProjectionService.setPublishing(token, current.screenRequest, enabled);
    }

    public static void stopScreen(String token) {
        if (current != null && current.token.equals(token)) current.stopScreenInternal();
    }

    private void stopScreenInternal() {
        String request = screenRequest;
        screenRequest = null;
        screenPublishing = false;
        if (request == null) return;
        ScreenProjectionService.stop(web.getContext(), token, request);
        if (ready && !closed) evaluateScreen("screenStop", request, false);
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
            stopScreenInternal();
            closed = true;
            if (current == this) current = null;
            CallsForegroundService.stop(web.getContext(), token);
            error(token, reason);
        }
        dispose();
    }

    private void close() {
        if (closed) return;
        stopScreenInternal();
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
        if (consentOwner != null && consentOwner.web.getContext() == activity) {
            consentOwner = null;
            consentRequest = null;
        }
        if (current != null && current.web.getContext() == activity)
            current.rendererFailed("Android Activity destroyed");
    }
}
