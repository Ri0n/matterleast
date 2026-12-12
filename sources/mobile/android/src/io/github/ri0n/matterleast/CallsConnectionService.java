// SPDX-License-Identifier: MIT
package io.github.ri0n.matterleast;

import android.app.PendingIntent;
import android.app.Activity;
import android.app.AlertDialog;
import android.os.Build;
import android.os.OutcomeReceiver;
import android.telecom.CallAudioState;
import android.telecom.CallEndpoint;
import android.telecom.CallEndpointException;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;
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
    interface CallScreenObserver {
        void updateCallScreenPolicy();
    }

    private static WeakReference<CallScreenObserver> screenObserver = new WeakReference<>(null);

    // Observer registration and delivery are confined to the Android main
    // thread; read the current entry at delivery time, never a queued route.
    static void observeCallScreen(CallScreenObserver observer) {
        screenObserver = new WeakReference<>(observer);
    }

    static void stopObservingCallScreen(CallScreenObserver observer) {
        if (screenObserver.get() == observer) screenObserver.clear();
    }

    private static void callScreenChanged() {
        MAIN.post(() -> {
            CallScreenObserver observer = screenObserver.get();
            if (observer != null) observer.updateCallScreenPolicy();
        });
    }

    static synchronized boolean isActiveEarpieceCall() {
        return current != null && current.phase == Phase.ACTIVE
                && current.connection != null && current.connection.earpiece;
    }

    private enum Phase { RINGING, JOINING, ACTIVE }

    private static final class Entry {
        final Context context;
        final String token, title, caller;
        final long deadline;
        CallConnection connection;
        Phase phase = Phase.RINGING;
        String mediaToken;
        boolean foreground, uiAdmitted;
        boolean outgoing;
        ColdActions cold;

        Entry(Context context, String token, String title, String caller, int timeout) {
            this.context = context.getApplicationContext();
            this.token = token;
            this.title = title;
            this.caller = caller;
            deadline = SystemClock.elapsedRealtime() + timeout;
        }
    }

    // Cold transport supplies only opaque, private PendingIntents. Once
    // claimed by Qt, all subsequent actions use its normal live tokens.
    interface ColdActions {
        PendingIntent intent(String action);
        void rejected(boolean userAction);
    }

    static synchronized boolean isCold(String token) {
        return current != null && current.token.equals(token) && current.cold != null;
    }

    static synchronized boolean isClaimedIncoming(String token) {
        return current != null && current.token.equals(token) && !current.outgoing && current.cold == null;
    }

    static synchronized PendingIntent coldIntent(String token, String action) {
        return isCold(token) ? current.cold.intent(action) : null;
    }

    public static synchronized int adoptCold(String token, boolean visible) {
        if (!isCold(token) || current.deadline <= SystemClock.elapsedRealtime()) return 0;
        current.cold = null;
        current.foreground = visible;
        updatePresentation(current);
        return (int) Math.max(1, current.deadline - SystemClock.elapsedRealtime());
    }

    public static synchronized void presentIncoming(String token, boolean visible) {
        if (current == null || !current.token.equals(token) || current.outgoing
                || current.foreground == visible) return;
        current.foreground = visible;
        updatePresentation(current);
    }

    private static void updatePresentation(Entry entry) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.phase != Phase.RINGING) return;
                if (entry.foreground) {
                    IncomingCallActivity.close(entry.token);
                    CallNotifications.cancelNotification(entry.context, entry.token);
                } else if (entry.uiAdmitted) {
                    postIncoming(entry);
                }
            }
        });
    }

    private static void postIncoming(Entry entry) {
        long remaining = entry.deadline - SystemClock.elapsedRealtime();
        if (remaining <= 0) {
            end(entry, DisconnectCause.MISSED);
            return;
        }
        if (!CallNotifications.postNotification(entry.context, entry.token, entry.title,
                entry.caller, (int) remaining)) {
            android.util.Log.w("MatterLeast", "Incoming call notification not posted");
            reject(entry, "decline");
        }
    }

    private static PhoneAccountHandle handle(Context context) {
        return new PhoneAccountHandle(new ComponentName(context, CallsConnectionService.class),
                                      "matterleast-voip");
    }

    @SuppressWarnings("deprecation") // Required by our ConnectionService on supported Android releases.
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
        if (current != null) {
            // The incoming notification capability and media instance have
            // different tokens. Bind once, only after Qt admitted this call.
            if (current.outgoing || current.phase != Phase.JOINING || current.mediaToken != null) return 2;
            current.mediaToken = token;
            return current.connection != null ? 0 : 1;
        }
        TelecomManager manager = context.getSystemService(TelecomManager.class);
        if (manager == null) return 0;
        try {
            PhoneAccountHandle account = register(context, manager);
            if (!manager.isOutgoingCallPermitted(account)) return 2;
            Entry entry = new Entry(context, token, "MatterLeast", "MatterLeast", 25000);
            entry.outgoing = true;
            entry.mediaToken = token;
            entry.phase = Phase.JOINING;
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
            connection.setConnectionProperties(Connection.PROPERTY_SELF_MANAGED);
            connection.setAudioModeIsVoip(true);
            connection.setAddress(request.getAddress(), TelecomManager.PRESENTATION_ALLOWED);
            connection.setDialing();
            MAIN.post(() -> CallsWebView.serviceReady(entry.mediaToken));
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
    public static int reportIncoming(Context context, String token,
                                     String title, String caller, int timeout) {
        return reportIncoming(context, token, title, caller, timeout, null);
    }

    static synchronized int reportIncoming(Context context, String token,
                                           String title, String caller, int timeout, ColdActions cold) {
        if (context == null || timeout <= 0) return 2;
        TelecomManager manager = context.getSystemService(TelecomManager.class);
        if (manager == null) {
            android.util.Log.i("MatterLeast", "Incoming call: Telecom unavailable");
            return 0;
        }
        if (current != null) {
            android.util.Log.i("MatterLeast", "Incoming call: another Telecom call exists");
            return 2;
        }
        try {
            PhoneAccountHandle account = register(context, manager);
            if (!manager.isIncomingCallPermitted(account)) {
                android.util.Log.w("MatterLeast", "Incoming call: Telecom admission denied");
                return 2;
            }
            Entry entry = new Entry(context, token, title, caller, timeout);
            entry.cold = cold;
            current = entry;
            Bundle extras = new Bundle();
            extras.putString(TOKEN, token);
            manager.addNewIncomingCall(account, extras);
            android.util.Log.i("MatterLeast", "Incoming call submitted to Telecom");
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
                    || (entry.phase == Phase.RINGING && entry.deadline <= SystemClock.elapsedRealtime())
                    || entry.connection != null)
                return Connection.createFailedConnection(new DisconnectCause(DisconnectCause.CANCELED));
            CallConnection connection = new CallConnection(entry);
            entry.connection = connection;
            connection.setConnectionProperties(Connection.PROPERTY_SELF_MANAGED);
            connection.setAudioModeIsVoip(true);
            connection.setCallerDisplayName(entry.caller, TelecomManager.PRESENTATION_ALLOWED);
            if (entry.phase == Phase.ACTIVE) connection.setActive();
            else connection.setRinging();
            if (entry.mediaToken != null) MAIN.post(() -> CallsWebView.serviceReady(entry.mediaToken));
            return connection;
        }
    }

    @Override
    public void onCreateIncomingConnectionFailed(PhoneAccountHandle account, ConnectionRequest request) {
        android.util.Log.w("MatterLeast", "Telecom failed to create incoming connection");
        synchronized (CallsConnectionService.class) {
            if (current != null && !current.outgoing && current.token.equals(requestToken(request)))
                reject(current, "decline");
        }
    }

    // The Android 13+ CallStyle permission exemption applies only to
    // Telecom-admitted self-managed calls, not generic push notifications.
    static synchronized boolean isAdmittedIncoming(String token) {
        return current != null && current.token.equals(token) && !current.outgoing
                && current.phase == Phase.RINGING && current.connection != null
                && current.uiAdmitted;
    }

    static synchronized long remainingInvitation(String token) {
        return current != null && current.token.equals(token) && !current.outgoing
                && current.phase == Phase.RINGING
                ? Math.max(0, current.deadline - SystemClock.elapsedRealtime()) : 0;
    }

    private static synchronized void expire(Entry entry) {
        if (current == entry && entry.phase == Phase.RINGING)
            end(entry, DisconnectCause.MISSED);
    }

    public static void connecting(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current != null && current.token.equals(token)) {
                    if (current.phase == Phase.RINGING) current.phase = Phase.JOINING;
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
                current.phase = Phase.ACTIVE;
                CallNotifications.cancelNotification(current.context, token);
                if (current.connection != null) current.connection.setActive();
                callScreenChanged();
            }
        });
    }

    // Outgoing has no notification-side identity. For incoming, the
    // shared CallsSession snapshot still confirms the expected call ID.
    public static void mediaConnected(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (current != null && current.outgoing && token.equals(current.mediaToken))
                    connected(current.token);
            }
        });
    }

    static synchronized void finishMedia(String token) {
        if (current != null && token.equals(current.mediaToken))
            end(current, DisconnectCause.LOCAL);
    }

    // A queued expiry from FCM must not destroy a handle already adopted by Qt.
    public static void finishCold(String token) {
        MAIN.post(() -> {
            synchronized (CallsConnectionService.class) {
                if (isCold(token)) end(current, DisconnectCause.MISSED);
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
        callScreenChanged();
        IncomingCallActivity.close(entry.token);
        CallNotifications.cancelNotification(entry.context, entry.token);
        if (entry.connection != null) {
            entry.connection.setDisconnected(new DisconnectCause(cause));
            entry.connection.destroy();
        }
    }

    private static void reject(Entry entry, String action) {
        reject(entry, action, false);
    }

    private static void reject(Entry entry, String action, boolean userAction) {
        if (current != entry) return;
        end(entry, DisconnectCause.REJECTED);
        if (entry.mediaToken != null) CallsWebView.requestHangup(entry.mediaToken);
        else if (entry.cold != null) MAIN.post(() -> entry.cold.rejected(userAction));
        else {
            // A platform presentation failure is not the user's decision to
            // dismiss an authenticated invitation. Keep it available in Qt.
            String result = !userAction && "decline".equals(action) ? "unavailable" : action;
            CallNotifications.dispatchNotificationAction(entry.token + ":" + result);
        }
    }

    public static void showAudioRoutes(Context context) {
        if (!(context instanceof Activity)) return;
        Activity activity = (Activity) context;
        CallConnection connection;
        synchronized (CallsConnectionService.class) {
            connection = current == null ? null : current.connection;
        }
        if (connection == null) return;
        if (Build.VERSION.SDK_INT >= 34) connection.showEndpoints(activity);
        else connection.showLegacyRoutes(activity);
    }

    private static final class CallConnection extends Connection {
        final Entry entry;

        private List<CallEndpoint> endpoints = new ArrayList<>();
        private CallEndpoint selectedEndpoint;
        private boolean earpiece; // Unknown route is never treated as earpiece.

        CallConnection(Entry entry) { this.entry = entry; }

        @Override public void onAvailableCallEndpointsChanged(List<CallEndpoint> available) {
            endpoints = new ArrayList<>(available);
        }

        @Override public void onCallEndpointChanged(CallEndpoint endpoint) {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.connection != this) return;
                selectedEndpoint = endpoint;
                updateEarpiece(endpoint != null && endpoint.getEndpointType() == CallEndpoint.TYPE_EARPIECE);
            }
        }

        @Override @SuppressWarnings("deprecation")
        public void onCallAudioStateChanged(CallAudioState state) {
            super.onCallAudioStateChanged(state);
            if (Build.VERSION.SDK_INT >= 34) return;
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.connection != this) return;
                updateEarpiece(state != null && state.getRoute() == CallAudioState.ROUTE_EARPIECE);
            }
        }

        // Called with the service monitor held, by the matching connection.
        private void updateEarpiece(boolean value) {
            if (earpiece == value) return;
            earpiece = value;
            callScreenChanged();
        }

        void showEndpoints(Activity activity) {
            List<CallEndpoint> choices = new ArrayList<>(endpoints);
            if (choices.isEmpty()) return;
            String[] labels = new String[choices.size()];
            int checked = -1;
            for (int i = 0; i < choices.size(); i++) {
                CallEndpoint endpoint = choices.get(i);
                labels[i] = endpoint.getEndpointName().toString();
                if (selectedEndpoint != null
                        && endpoint.getIdentifier().equals(selectedEndpoint.getIdentifier())) checked = i;
            }
            new AlertDialog.Builder(activity).setTitle("Audio output")
                    .setSingleChoiceItems(labels, checked, (dialog, index) -> {
                        dialog.dismiss();
                        CallEndpoint endpoint = choices.get(index);
                        synchronized (CallsConnectionService.class) {
                            if (current != entry || !endpoints.contains(endpoint)) return;
                            requestCallEndpointChange(endpoint, activity.getMainExecutor(),
                                    new OutcomeReceiver<Void, CallEndpointException>() {
                                @Override public void onResult(Void result) {}
                                @Override public void onError(CallEndpointException error) {
                                    android.widget.Toast.makeText(activity,
                                            "Could not change audio output", android.widget.Toast.LENGTH_SHORT).show();
                                }
                            });
                        }
                    }).setNegativeButton(android.R.string.cancel, null).show();
        }

        @SuppressWarnings("deprecation")
        void showLegacyRoutes(Activity activity) {
            CallAudioState state = getCallAudioState();
            if (state == null) return;
            int[] routes = { CallAudioState.ROUTE_EARPIECE, CallAudioState.ROUTE_SPEAKER,
                    CallAudioState.ROUTE_WIRED_HEADSET, CallAudioState.ROUTE_BLUETOOTH };
            String[] names = { "Earpiece", "Speaker", "Wired headset", "Bluetooth" };
            ArrayList<Integer> choices = new ArrayList<>();
            ArrayList<String> labels = new ArrayList<>();
            int checked = -1;
            for (int i = 0; i < routes.length; i++) {
                if ((state.getSupportedRouteMask() & routes[i]) == 0) continue;
                if (state.getRoute() == routes[i]) checked = choices.size();
                choices.add(routes[i]);
                labels.add(names[i]);
            }
            if (choices.isEmpty()) return;
            new AlertDialog.Builder(activity).setTitle("Audio output")
                    .setSingleChoiceItems(labels.toArray(new String[0]), checked, (dialog, index) -> {
                        dialog.dismiss();
                        synchronized (CallsConnectionService.class) {
                            if (current == entry) setAudioRoute(choices.get(index));
                        }
                    }).setNegativeButton(android.R.string.cancel, null).show();
        }

        @Override public void onShowIncomingCallUi() {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.phase != Phase.RINGING) return;
                entry.uiAdmitted = true;
                android.util.Log.i("MatterLeast", "Telecom incoming UI admitted; foreground=" + entry.foreground);
                if (!entry.foreground) postIncoming(entry);
            }
        }

        @Override public void onAnswer() {
            synchronized (CallsConnectionService.class) {
                if (current != entry || entry.phase != Phase.RINGING) return;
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
                reject(entry, entry.phase != Phase.RINGING ? "hangup" : "decline", true);
            }
        }
    }
}
