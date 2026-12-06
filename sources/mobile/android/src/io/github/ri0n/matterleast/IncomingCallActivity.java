// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.Activity;
import android.app.KeyguardManager;
import android.app.PendingIntent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

// The lock screen never exposes the Qt chat or starts media automatically.
public final class IncomingCallActivity extends Activity {
    private static IncomingCallActivity current;
    private final Handler main = new Handler(Looper.getMainLooper());
    private String token;
    private boolean answering;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        token = getIntent().getData() == null ? null : getIntent().getData().getSchemeSpecificPart();
        long remaining = CallsConnectionService.remainingInvitation(token);
        if (remaining <= 0) { finish(); return; }
        current = this;
        setShowWhenLocked(true);
        setTurnScreenOn(true);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        int padding = Math.round(24 * getResources().getDisplayMetrics().density);
        layout.setPadding(padding, padding, padding, padding);
        TextView name = new TextView(this);
        name.setText("MatterLeast");
        name.setTextSize(26);
        layout.addView(name);
        TextView label = new TextView(this);
        label.setText("Incoming audio call");
        label.setTextSize(18);
        label.setPadding(0, padding, 0, padding);
        layout.addView(label);
        Button accept = new Button(this);
        accept.setText("Accept");
        accept.setOnClickListener(view -> accept());
        layout.addView(accept, new LinearLayout.LayoutParams(-1, -2));
        Button decline = new Button(this);
        decline.setText("Decline");
        decline.setOnClickListener(view -> dispatch("decline"));
        layout.addView(decline, new LinearLayout.LayoutParams(-1, -2));
        setContentView(layout);
        main.postDelayed(this::finish, remaining);
    }

    private void accept() {
        if (answering) return;
        KeyguardManager keyguard = getSystemService(KeyguardManager.class);
        if (keyguard != null && keyguard.isKeyguardLocked()) {
            answering = true;
            keyguard.requestDismissKeyguard(this, new KeyguardManager.KeyguardDismissCallback() {
                @Override public void onDismissSucceeded() { dispatch("accept"); }
                @Override public void onDismissCancelled() { answering = false; }
                @Override public void onDismissError() { answering = false; }
            });
        } else dispatch("accept");
    }

    private void dispatch(String action) {
        if (CallsConnectionService.remainingInvitation(token) > 0) {
            try {
                CallNotifications.notificationIntent(this, token, action).send();
            } catch (PendingIntent.CanceledException ignored) {}
        }
        finish();
    }

    static void close(String token) {
        if (current != null && token.equals(current.token)) current.finish();
    }

    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        if (current == this) current = null;
        super.onDestroy();
    }
}
