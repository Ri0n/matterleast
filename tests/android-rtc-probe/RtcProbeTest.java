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

    private void checkCall(WebView web, String button, Bundle report) throws Exception {
        evaluate(web, "document.getElementById('" + button + "').click()");
        report.putString(button, waitStatus(web, "PASS:"));
        report.putString(button + "_stats",
                evaluate(web, "document.getElementById('stats').textContent"));
        String stopped = evaluate(web,
                "(() => {const s=current; const tracks=s.stream.getTracks();"
                + "document.getElementById('stop').click();"
                + "return current===null && tracks.every(t=>t.readyState==='ended')"
                + " && s.a.signalingState==='closed' && s.b.signalingState==='closed';})()");
        if (!"true".equals(stopped))
            throw new AssertionError("Media resources still active after Stop");
        report.putString(button + "_cleanup", "PASS");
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
            waitStatus(web, "Ready:");
            checkCall(web, "audio", report);
            checkCall(web, "video", report);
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
