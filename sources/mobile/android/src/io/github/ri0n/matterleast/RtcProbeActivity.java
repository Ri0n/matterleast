// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.webkit.ConsoleMessage;
import android.webkit.PermissionRequest;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.util.ArrayList;

public final class RtcProbeActivity extends Activity {
    private static final String HOST = "appassets.androidplatform.net";
    private static final String PAGE = "https://" + HOST + "/rtc-probe/index.html";
    private static final int MEDIA_REQUEST = 412;
    private WebView web;
    private PermissionRequest pending;

    public static void open(Context context) {
        if (context instanceof Activity)
            context.startActivity(new Intent(context, RtcProbeActivity.class));
    }

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        TextView version = new TextView(this);
        android.content.pm.PackageInfo provider = WebView.getCurrentWebViewPackage();
        version.setText("System WebView: " + (provider == null ? "unknown" : provider.versionName));
        layout.addView(version);
        web = new WebView(this);
        layout.addView(web, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(layout);

        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setAllowFileAccessFromFileURLs(false);
        settings.setAllowUniversalAccessFromFileURLs(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setMediaPlaybackRequiresUserGesture(false);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                return true;
            }

            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                Uri url = request.getUrl();
                if ("https".equals(url.getScheme()) && HOST.equals(url.getHost())
                        && url.getPort() == -1 && url.getQuery() == null) {
                    String path = url.getPath();
                    String asset = "/rtc-probe/index.html".equals(path) ? "index.html"
                            : "/rtc-probe/rtc.js".equals(path) ? "rtc.js"
                            : "/rtc-probe/calls-media.js".equals(path) ? "calls-media.js" : null;
                    if (asset != null) {
                        try {
                            return new WebResourceResponse(
                                    asset.endsWith(".js") ? "application/javascript" : "text/html",
                                    "UTF-8", getAssets().open("rtc-probe/" + asset));
                        } catch (IOException ignored) {}
                    }
                }
                // No external pages or resources, including failed local loads.
                return new WebResourceResponse("text/plain", "UTF-8", 403, "Forbidden",
                        java.util.Collections.emptyMap(), new ByteArrayInputStream(new byte[0]));
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onPermissionRequest(PermissionRequest request) {
                if (pending != null || !("https://" + HOST).equals(request.getOrigin().toString())
                        && !("https://" + HOST + "/").equals(request.getOrigin().toString())) {
                    request.deny();
                    return;
                }
                ArrayList<String> missing = new ArrayList<>();
                for (String resource : request.getResources()) {
                    String permission = androidPermission(resource);
                    if (permission == null) {
                        request.deny();
                        return;
                    }
                    if (checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED
                            && !missing.contains(permission))
                        missing.add(permission);
                }
                if (missing.isEmpty()) {
                    request.grant(request.getResources());
                } else {
                    pending = request;
                    requestPermissions(missing.toArray(new String[0]), MEDIA_REQUEST);
                }
            }
            @Override
            public void onPermissionRequestCanceled(PermissionRequest request) {
                if (pending == request)
                    pending = null;
            }
            @Override
            public boolean onConsoleMessage(ConsoleMessage message) {
                android.util.Log.i("MatterLeastRtcProbe", message.message());
                return true;
            }
        });
        web.loadUrl(PAGE);
    }

    private static String androidPermission(String resource) {
        if (PermissionRequest.RESOURCE_AUDIO_CAPTURE.equals(resource))
            return Manifest.permission.RECORD_AUDIO;
        if (PermissionRequest.RESOURCE_VIDEO_CAPTURE.equals(resource))
            return Manifest.permission.CAMERA;
        return null;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code != MEDIA_REQUEST || pending == null)
            return;
        PermissionRequest request = pending;
        pending = null;
        for (String resource : request.getResources()) {
            String permission = androidPermission(resource);
            if (permission == null || checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
                request.deny();
                return;
            }
        }
        request.grant(request.getResources());
    }

    @Override
    protected void onStop() {
        super.onStop();
        // This experiment has no background capture contract.
        if (pending == null)
            finish();
    }

    @Override
    protected void onDestroy() {
        if (pending != null) {
            pending.deny();
            pending = null;
        }
        if (web != null) {
            ((android.view.ViewGroup) web.getParent()).removeView(web);
            web.destroy();
            web = null;
        }
        super.onDestroy();
    }
}
