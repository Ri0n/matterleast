// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.webkit.PermissionRequest;
import android.webkit.WebView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;

public final class RtcProbeActivity extends Activity {
    private static final int MEDIA_REQUEST = 412;
    private RtcWebView web;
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
        web = new RtcWebView(this, true, this::requestMedia,
                request -> { if (pending == request) pending = null; },
                () -> {}, error -> finish());
        layout.addView(web, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(layout);
        web.load();
    }

    private void requestMedia(PermissionRequest request) {
        if (pending != null) {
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
            web.dispose();
            web = null;
        }
        super.onDestroy();
    }
}
