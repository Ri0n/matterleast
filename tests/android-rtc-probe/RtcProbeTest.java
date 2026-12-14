// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebView;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

public final class RtcProbeTest extends Instrumentation {
    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        start();
    }

    private static WebView findWebView(View view) {
        if (view instanceof WebView)
            return (WebView) view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) {
                WebView child = findWebView(group.getChildAt(i));
                if (child != null)
                    return child;
            }
        }
        return null;
    }

    private String evaluate(WebView web, String script) throws Exception {
        CountDownLatch done = new CountDownLatch(1);
        AtomicReference<String> result = new AtomicReference<>();
        runOnMainSync(() -> web.evaluateJavascript(script, value -> {
            result.set(value);
            done.countDown();
        }));
        if (!done.await(5, TimeUnit.SECONDS))
            throw new AssertionError("JavaScript callback timeout");
        return result.get();
    }

    private String waitStatus(WebView web, String prefix) throws Exception {
        long deadline = SystemClock.elapsedRealtime() + 60000;
        String status;
        do {
            status = evaluate(web, "document.getElementById('status')?.textContent || ''");
            if (status != null && status.startsWith("\"" + prefix))
                return status;
            if (status != null && status.startsWith("\"FAIL:"))
                throw new AssertionError(status);
            SystemClock.sleep(500);
        } while (SystemClock.elapsedRealtime() < deadline);
        throw new AssertionError("Timed out waiting for " + prefix + ": " + status);
    }

    @Override
    public void onStart() {
        Bundle report = new Bundle();
        Activity activity = null;
        int result = Activity.RESULT_CANCELED;
        try {
            Intent intent = new Intent(getTargetContext(), RtcProbeActivity.class);
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            activity = startActivitySync(intent);
            final Activity started = activity;
            AtomicReference<WebView> view = new AtomicReference<>();
            runOnMainSync(() -> view.set(findWebView(started.getWindow().getDecorView())));
            WebView web = view.get();
            if (web == null)
                throw new AssertionError("No system WebView");
            // DevTools is available only in this test APK, never the app.
            runOnMainSync(() -> WebView.setWebContentsDebuggingEnabled(true));
            waitStatus(web, "Ready:");
            // Exercise the same data-JPEG decode and manual canvas frame
            // primitives required by the new production screen sender.
            evaluate(web, "(function(){"
                    + "window.__screenFrameProbe='pending';"
                    + "try {const c=document.createElement('canvas');c.width=c.height=16;"
                    + "const ctx=c.getContext('2d');ctx.fillStyle='red';ctx.fillRect(0,0,16,16);"
                    + "const i=new Image();"
                    + "i.onerror=()=>window.__screenFrameProbe='JPEG decode failed';"
                    + "i.onload=()=>{let s;try {ctx.drawImage(i,0,0);"
                    + "s=c.captureStream(0);const t=s.getVideoTracks()[0];t.requestFrame();"
                    + "window.__screenFrameProbe='pass';}"
                    + "catch(e){window.__screenFrameProbe=String(e);}"
                    + "finally{if(s)s.getTracks().forEach(t=>t.stop());}};"
                    + "i.src=c.toDataURL('image/jpeg');}"
                    + "catch(e){window.__screenFrameProbe=String(e);}})()");
            long frameDeadline = SystemClock.elapsedRealtime() + 10000;
            String frameStatus;
            do {
                frameStatus = evaluate(web, "window.__screenFrameProbe");
                if (!"\"pending\"".equals(frameStatus)) break;
                SystemClock.sleep(100);
            } while (SystemClock.elapsedRealtime() < frameDeadline);
            if (!"\"pass\"".equals(frameStatus))
                throw new AssertionError("Screen canvas probe: " + frameStatus);
            android.util.Log.i("MatterLeastRtcProbe", "RTC_WEBVIEW_READY");
            long deadline = SystemClock.elapsedRealtime() + 240000;
            while (!"true".equals(evaluate(web, "window.__rtcdDone === true"))) {
                if (SystemClock.elapsedRealtime() >= deadline)
                    throw new AssertionError("Conference or capture cleanup timeout");
                SystemClock.sleep(500);
            }
            report.putString("result", "RTC_PROBE_PASS");
            result = Activity.RESULT_OK;
        } catch (Exception | AssertionError error) {
            report.putString("result", "RTC_PROBE_FAIL: " + error);
        } finally {
            if (activity != null) {
                final Activity closing = activity;
                runOnMainSync(closing::finish);
                waitForIdleSync();
            }
            finish(result, report);
        }
    }
}
