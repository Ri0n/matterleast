// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Activity;
import android.net.Uri;
import android.webkit.ConsoleMessage;
import android.webkit.PermissionRequest;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.util.function.Consumer;

// One private local origin, no external navigation or network resources.
final class RtcWebView extends WebView {
    static final String ORIGIN = "https://appassets.androidplatform.net";
    private final String page;

    RtcWebView(Activity activity, boolean diagnostic,
               Consumer<PermissionRequest> permission, Consumer<PermissionRequest> canceled,
               Runnable ready, Consumer<String> failed) {
        super(activity);
        page = ORIGIN + (diagnostic ? "/rtc-probe/index.html" : "/rtc-probe/call.html");
        WebSettings settings = getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setMediaPlaybackRequiresUserGesture(false);
        setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                return true;
            }

            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                Uri url = request.getUrl();
                String asset = null;
                if ("https".equals(url.getScheme())
                        && "appassets.androidplatform.net".equals(url.getHost())
                        && url.getPort() == -1 && url.getQuery() == null
                        && url.getUserInfo() == null && "GET".equals(request.getMethod())) {
                    String path = url.getPath();
                    if ("/rtc-probe/calls-media.js".equals(path))
                        asset = "calls-media.js";
                    else if (diagnostic && "/rtc-probe/index.html".equals(path))
                        asset = "index.html";
                    else if (diagnostic && "/rtc-probe/rtc.js".equals(path))
                        asset = "rtc.js";
                    else if (!diagnostic && "/rtc-probe/call.html".equals(path))
                        asset = "call.html";
                    else if (!diagnostic && "/rtc-probe/calls-bridge.js".equals(path))
                        asset = "calls-bridge.js";
                }
                if (asset != null) {
                    try {
                        return new WebResourceResponse(
                                asset.endsWith(".js") ? "application/javascript" : "text/html",
                                "UTF-8", activity.getAssets().open("rtc-probe/" + asset));
                    } catch (IOException ignored) {}
                }
                return new WebResourceResponse("text/plain", "UTF-8", 403, "Forbidden",
                        java.util.Collections.emptyMap(), new ByteArrayInputStream(new byte[0]));
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                if (page.equals(url))
                    ready.run();
            }

            @Override
            public boolean onRenderProcessGone(WebView view, RenderProcessGoneDetail detail) {
                String reason = "System WebView renderer terminated: didCrash=" + detail.didCrash()
                        + ", priority=" + detail.rendererPriorityAtExit();
                android.util.Log.e("MatterLeastRtcProbe", reason);
                failed.accept(reason);
                return true; // The owner removes and destroys this dead WebView.
            }
        });
        setWebChromeClient(new WebChromeClient() {
            @Override
            public void onPermissionRequest(PermissionRequest request) {
                if (!ORIGIN.equals(request.getOrigin().toString())
                        && !(ORIGIN + "/").equals(request.getOrigin().toString())) {
                    request.deny();
                    return;
                }
                permission.accept(request);
            }
            @Override
            public void onPermissionRequestCanceled(PermissionRequest request) {
                canceled.accept(request);
            }
            @Override
            public boolean onConsoleMessage(ConsoleMessage message) {
                if (diagnostic)
                    android.util.Log.i("MatterLeastRtcProbe", message.message());
                return true;
            }
        });
    }

    void load() { loadUrl(page); }

    void dispose() {
        if (getParent() instanceof android.view.ViewGroup)
            ((android.view.ViewGroup) getParent()).removeView(this);
        destroy();
    }
}
