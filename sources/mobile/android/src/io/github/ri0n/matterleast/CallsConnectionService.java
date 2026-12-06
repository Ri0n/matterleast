// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.os.Bundle;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.telecom.Connection;
import android.telecom.ConnectionRequest;
import android.telecom.ConnectionService;
import android.telecom.DisconnectCause;
import android.telecom.PhoneAccount;
import android.telecom.PhoneAccountHandle;
import android.telecom.TelecomManager;

// One platform handle for the already authenticated Qt invitation. No server
// credentials, transport, media or durable call state in Android Telecom.
public final class CallsConnectionService extends ConnectionService {
    private static final String TOKEN = "io.github.ri0n.matterleast.CALL_TOKEN";
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static Entry current;

    private static final class Entry {
        final Context context;
        final String token, title, caller;
        final long deadline;
        CallConnection connection;
        boolean joining, active;
        boolean outgoing;

        Entry(Context context, String token, String title, String caller, int timeout) {
            this.context = context.getApplicationContext();
            this.token = token;
            this.title = title;
            this.caller = caller;
            deadline = SystemClock.elapsedRealtime() + timeout;
        }
    }

    private static PhoneAccountHandle handle(Context context) {
        return new PhoneAccountHandle(new ComponentName(context, CallsConnectionService.class),
                                      "matterleast-voip");
    }

    private static PhoneAccountHandle register(Context context, TelecomManager manager) {
        PhoneAccountHandle account = handle(context);
        manager.registerPhoneAccount(PhoneAccount.builder(account, "MatterLeast")
                .setCapabilities(PhoneAccount.CAPABILITY_SELF_MANAGED)
                .addSupportedUriScheme(PhoneAccount.SCHEME_SIP)
                .build());
        return account;
    }

    // 0: Telecom unavailable or incoming handle reused; 1: await admission; 2: rejected.
    static synchronized int reportMedia(Context context, String token) {
        if (current != null) return !current.outgoing && current.joining ? 0 : 2;
        TelecomManager manager = context.getSystemService(TelecomManager.class);
        if (manager == null) return 0;
        try {
            PhoneAccountHandle account = register(context, manager);
            if (!manager.isOutgoingCallPermitted(account)) return 2;
            Entry entry = new Entry(context, token, "MatterLeast", "MatterLeast", 25000);
            entry.outgoing = true;
            current = entry;
            Bundle extras = new Bundle();
            extras.putString(TOKEN, token);
            Bundle args = new Bundle();
            args.putParcelable(TelecomManager.EXTRA_PHONE_ACCOUNT_HANDLE, account);
            args.putBundle(TelecomManager.EXTRA_OUTGOING_CALL_EXTRAS, extras);
            // Opaque application address, never a real telephone number or server ID.
            manager.placeCall(Uri.fromParts(PhoneAccount.SCHEME_SIP, "matterleast@localhost", null), args);
            MAIN.postDelayed(() -> {
                synchronized (CallsConnectionService.class) {
                    if (current == entry && entry.connection == null)
                        reject(entry, "hangup");
                }
            }, 25000);
            return 1;
        } catch (RuntimeException failed) {
            current = null;
            android.util.Log.w("MatterLeast", "Telecom outgoing call registration failed", failed);
            return 2;
        }
    }

    @Override public Connection onCreateOutgoingConnection(PhoneAccountHandle account,
                                                            ConnectionRequest request) {
        synchronized (CallsConnectionService.class) {
            Entry entry = current;
            if (entry == null || !entry.outgoing || !entry.token.equals(requestToken(request))
                    || entry.connection != null)
                return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.CANCELED));
            CallConnection connection = new CallConnection(entry);
            entry.connection = connection;
            entry.joining = true;
            connection.setConnectionProperties(Connection.PROPERTY_SELF_MANAGED);
            connection.setAudioModeIsVoip(true);
            connection.setAddress(request.getAddress(), TelecomManager.PRESENTATION_ALLOWED);
            connection.setDialing();
            MAIN.post(() -> CallsWebView.serviceReady(entry.token));
            return connection;
        }
    }

    @Override public void onCreateOutgoingConnectionFailed(PhoneAccountHandle account, ConnectionRequest request) {
        synchronized (CallsConnectionService.class) {
            if (current != null && current.outgoing && current.token.equals(requestToken(request)))
                reject(current, "hangup");
        }
    }

    // 0: Telecom unavailable; 1: submission accepted; 2: rejected.
    public static synchronized int reportIncoming(Context context, String token,
                                                  String title, String caller, int timeout) {
        if (context == null || timeout <= 0) return 2;
        TelecomManager manager = context.getSystemService(TelecomManager.class);
        if (manager == null) return 0;
        if (current != null) return 2;
        try {
            PhoneAccountHandle account = register(context, manager);
            if (!manager.isIncomingCallPermitted(account)) return 2;
            Entry entry = new Entry(context, token, title, caller, timeout);
            current = entry;
            Bundle extras = new Bundle();
            extras.putString(TOKEN, token);
            manager.addNewIncomingCall(account, extras);
            MAIN.postDelayed(() -> expire(entry), timeout);
            return 1;
        } catch (RuntimeException failed) {
            current = null;
            android.util.Log.w("MatterLeast", "Telecom incoming call registration failed", failed);
            return 2;
        }
    }

    private static String requestToken(ConnectionRequest request) {
        Bundle extras = request.getExtras();
        if (extras == null) return null;
        String token = extras.getString(TOKEN);
        if (token != null) return token;
        Bundle nested = extras.getBundle(TelecomManager.EXTRA_INCOMING_CALL_EXTRAS);
        if (nested == null) nested = extras.getBundle(TelecomManager.EXTRA_OUTGOING_CALL_EXTRAS);
        return nested == null ? null : nested.getString(TOKEN);
    }

    @Override
    public Connection onCreateIncomingConnection(PhoneAccountHandle account,
                                                               ConnectionRequest request) {
        synchronized (CallsConnectionService.class) {
            Entry entry = current;
            if (entry == null || entry.outgoing || !entry.token.equals(requestToken(request))
                    || entry.deadline <= SystemClock.elapsedRealtime() || entry.connection != null)
                return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.CANCELED));
            CallConnection connection = new CallConnection(entry);
            entry.connection = connection;
            connection.setConnectionProperties(Connection.PROPERTY_SELF_MANAGED);
            connection.setAudioModeIsVoip(true);
            connection.setCallerDisplayName(entry.caller, TelecomManager.PRESENTATION_ALLOWED);
            connection.setRinging();
            if (entry.active) MAIN.post(() -> connected(entry.token));
            return connection;
        }
    }

    @Override
    public void onCreateIncomingConnectionFailed(PhoneAccountHandle account, ConnectionRequest request) {
        synchronized (CallsConnectionService.class) {
            if (current != null && !current.outgoing && current.token.equals(requestToken(request)))
                reject(current, "decline");
        }
    }

    static synchronized long remainingInvitation(String token) {
        return current != null && current.token.equals(token) && !current.outgoing
                && !current.joining && !current.active
                ? Math.max(0, current.deadline - SystemClock.elapsedRealtime()) : 0;
    }

    private static synchronized void expire(Entry entry) {
        if (current == entry && !entry.joining && !entry.active)
            end(entry, DisconnectCause.MISSED);
    }

    public static void connecting(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current != null && current.token.equals(token)) {
                    current.joining = true;
                    IncomingCallActivity.close(token);
                    CallNotifications.cancelNotification(current.context, token);
                }
            }
        });
    }

    // Called from Qt only after the shared media session reaches Connected.
    public static void connected(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current == null || !current.token.equals(token)) return;
                current.active = true;
                CallNotifications.cancelNotification(current.context, token);
                if (current.connection != null) current.connection.setActive();
            }
        });
    }

    public static void finish(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current != null && current.token.equals(token))
                    end(current, DisconnectCause.LOCAL);
            }
        });
    }

    private static void end(Entry entry, int cause) {
        if (current != entry) return;
        current = null;
        IncomingCallActivity.close(entry.token);
        CallNotifications.cancelNotification(entry.context, entry.token);
        if (entry.connection != null) {
            entry.connection.setDisconnected(new DisconnectCause(cause));
            entry.connection.destroy();
        }
    }

    private static void reject(Entry entry, String action) {
        if (current != entry) return;
        end(entry, DisconnectCause.REJECTED);
        if (entry.outgoing) CallsWebView.requestHangup(entry.token);
        else CallNotifications.dispatchNotificationAction(entry.token + ":" + action);
    }

    private static final class CallConnection extends Connection {
        final Entry entry;

        CallConnection(Entry entry) { this.entry = entry; }

        @Override public void onShowIncomingCallUi() {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.active || entry.joining) return;
                long remaining = entry.deadline - SystemClock.elapsedRealtime();
                if (remaining <= 0) {
                    end(entry, DisconnectCause.MISSED);
                    return;
                }
                if (!CallNotifications.postNotification(entry.context, entry.token,
                        entry.title, entry.caller, (int) remaining))
                    reject(entry, "decline");
            }
        }

        @Override public void onAnswer() {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.active || entry.joining) return;
                // Accept must still resume Qt and obtain microphone permission.
                try {
                    CallNotifications.notificationIntent(entry.context, entry.token, "accept").send();
                } catch (PendingIntent.CanceledException failed) {
                    reject(entry, "decline");
                }
            }
        }

        @Override public void onAnswer(int videoState) { onAnswer(); }
        @Override public void onReject() { onDisconnect(); }
        @Override public void onAbort() { onDisconnect(); }
        @Override public void onDisconnect() {
            synchronized (CallsConnectionService.class) {
                reject(entry, entry.active || entry.joining ? "hangup" : "decline");
            }
        }
    }
}
