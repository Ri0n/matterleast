# B5 — Android lifecycle and notifications
Status: implementation in PR #486; Android/device acceptance and external push delivery pending. [Roadmap](../android-architecture-plan.md), [A2](a2-application-lifecycle.md), [A8](a8-remaining-ui-services.md).

## Existing
AccountManager retries/resyncs; shared notification policy and semantic targets extracted in A8. Desktop tray/DBus is not Android delivery. AnyKeep AndroidPlatformServices and packaging are reference patterns. Android process may be suspended/killed; a WebSocket alone cannot guarantee background delivery.
## Target / changes
Investigate current Mattermost server push APIs/provider constraints (official and self-hosted server, authentication, FCM/privacy, message payload and server versions) and Android background/notification/foreground-service restrictions before selecting delivery. Document observed server behavior and limitations, not speculative claims. Use Android notification channels, runtime permissions, account-scoped pending intents and secure storage. Lifecycle adapter reports foreground/resume/network changes; shared account runtime restores profile and resyncs, never duplicate sessions. No unnecessary wake lock or polling, no persistent service without explicit product justification. No false read acknowledgement on incidental initial viewport.
## Sequence / checks
B5.1 feasibility matrix and decision with maintainer; B5.2 lifecycle and foreground notifications; B5.3 selected background/push transport if feasible; B5.4 process death, permissions denied, VPN loss, resume, muting, account switch, notification routing, dedup, read consistency. Record actual delivery guarantees and supported setups before release. Pending.

## Foreground/suspend checkpoint

Quick reports application-active transitions through MobileController. On deactivation, stop read checkpoint scheduling, release typing subscriptions, cancel active voice recording, save the last legitimate viewport bookmark, flush the ordinary draft through DraftService and persist ViewNavigationSession. Resume reuses AccountManager::onNetworkChanged and retained sources; only already-observed read evidence can resume the checkpoint timer. No new sockets, background polling or foreground service. The C++ observation and typing handlers also reject inactive views, independently of the QML gate. Native permission/dialog transitions and real process-death behavior still require device verification. Notification delivery and push feasibility remain open; no background delivery guarantees.

## Automatic message media while inactive

MessageBubble and its image grid bind automatic preview demand to the visible
conversation or collection and the active application state. The parked channel
retains its source, rows and geometry when the thread is presented. Preview
loads (including inline external URLs and fallback stages) are deferred by the
Quick image item rather than clearing the data model or disconnecting the
account. Re-enabling demand starts the current file, not a previously replaced
file; cached/displayed images are retained. Explicit transfer actions and push
delivery are independent. A host Quick smoke regression checks actual HTTP
preview request counts for disabled/re-enabled demand and the delegate binding;
CI and Android physical-device validation are pending.

## Foreground notification presentation

Quick composes the existing core AccountNotifications once beside ApplicationRuntime, observes every authenticated connected account (including accounts hidden in the current View), and unwatches retiring sessions. The existing freshness, mute/Favorites, mention/CRT and own-post policy remains the sole eligibility decision. Exact focused account/channel/root visibility is supplied by Quick, including popup obscuration. Only the latest foreground banner is kept; PlainText, bounded excerpt, six-second expiry, no passive navigation or focus. Tap revalidates the exact NotificationTarget Backend and may select another View in the same active profile, then opens the post through AppNavigationService. Replaced banner tokens cannot activate newer notifications. Ephemeral notices are nonactionable. Suspension clears the banner; incoming calls are not presented as supported Calls. Native notification channels, permission, OS delivery, process-death/push feasibility and authenticated device routing remain pending. Quick smoke verifies replacement-token rejection and inactive suppression.

## B5.1 — documented push feasibility (2026-12-04)

This is a documentation review, not a verified live push experiment. The [custom mobile push guide](https://docs.mattermost.com/developers/contribute/more-info/mobile/push-notifications) requires a matching Mattermost Push Notification Service for custom clients. [Android registration](https://docs.mattermost.com/developers/contribute/more-info/mobile/push-notifications/android) uses a Firebase project for the custom package; the [push proxy configuration](https://docs.mattermost.com/developers/contribute/more-info/mobile/push-notifications/service) uses that project's server-side service-account credential and requires the Mattermost administrator to configure the proxy. The authenticated [session device API](https://docs.mattermost.com/api/reference/attach-device-extra-props) is PUT /api/v4/users/sessions/device (Android device identifier prefix android:). Registration alone does not make a token from our Firebase project deliverable through an unrelated proxy. Do not reuse the official app's identity or credentials.

| Delivery option | Prerequisites | Guarantee / decision |
| --- | --- | --- |
| Foreground WebSocket + in-app banner | Existing live session | Implemented; shared eligibility, no OS permission or external push dependency. |
| Native local notification while process is alive | Android notification channel, API 33+ POST_NOTIFICATIONS consent, exact-session secure tap routing | Possible incremental adapter; cannot promise delivery when suspended/killed. |
| FCM via self-hosted Mattermost push proxy | Matching Firebase project/package, administrator-configured proxy, session-token registration/rotation, permission and secure receiver | Feasible for explicitly configured deployments. Not a transparent feature for arbitrary Mattermost servers. Requires maintainer decision and real server/device acceptance. |
| Permanent socket service / polling | Persistent service and platform exemptions; still subject to device/background limits | Not selected as a substitute for push. Android [Doze guidance](https://developer.android.com/training/monitoring-device-state/doze-standby) recommends FCM over maintaining separate connections; [foreground service restrictions](https://developer.android.com/develop/background-work/services/fgs/restrictions-bg-start) and [notification permission](https://developer.android.com/develop/ui/compose/notifications/notification-permission) apply. |

For the opt-in FCM design: keep server private keys exclusively in the operator's proxy, never in the APK/repository. Associate the rotating installation token with each authenticated session; do not attach a token before user/admin opt-in. Keep account/server origin matching local and verify any notification target against the authenticated server; do not trust push message text as navigation authority. Prefer ID-only payloads where the server edition/configuration supports them ([privacy and self-hosted proxy](https://docs.mattermost.com/deploy/mobile-hpns)). Validate token replacement, manual disconnect/logout, duplicate push/WebSocket arrivals, multiple accounts on one server, denied permission, force-stop/process death, VPN and no-Google-services setups. No unconditional delivery promise, no claim of successful FCM test. Decision: support an opt-in operator-configured FCM build and keep the basic APK independent of Google services. Native local notification adapter can be implemented independently once secure tap routing is designed.

## B5.2 — native local delivery

Android-only adapter consumes the same AccountNotifications signal when Qt is inactive, while active Qt continues its existing in-app banner. No duplicated eligibility rules, push, polling, background service or extra network connection. Native Messages channel, private lock-screen content, explicit permission/settings button in the shared Notifications page (Android 13 runtime consent), no repeated startup permission prompt. The Java activity receives immutable one-shot PendingIntents containing only random process-local tokens; C++ keeps at most 32 exact-session NotificationTargets, deduplicates retained post IDs, invalidates on retirement and routes a single-use tap through the existing authenticated navigation after Qt resumes. On process restart old process-local notifications are cleared; a separately verified cold Telecom invitation can be retained. Delivery remains best-effort while the Qt process/network connection is alive. A denied permission or disabled channel silently suppresses OS delivery, without changing foreground banners. Device checks pending: granted/denied permission, background delivery while alive, tap routing, multiple accounts, retired session, lock screen, and process death. Native local delivery itself does not depend on FCM.

- Permission review: if the runtime prompt is no longer available after denial, the same settings control opens Android's app notification settings instead of silently doing nothing. Existing foreground smoke also rejects a replaced activation token and an invalid direct target using the shared navigation entry. JNI registration and Android public notification APIs checked against Qt/Android documentation; actual Android execution remains unverified.

## B5.3 — system call integration

- Native CallStyle on API 31+, action fallback on API 28–30. One self-managed PhoneAccount/ConnectionService, platform admission, no AndroidX or default dialer role. Accept uses the existing authenticated invitation and microphone-permission path; Decline is a private broadcast. A rejected admission must not create an independent ringing notification. Ordinary notification bursts cannot evict the live Telecom token. Foreground QML and background native presentation reuse the same admitted connection and remaining deadline; switching visibility hides/restores native presentation rather than creating a new call.
- Incoming and outgoing media entry share the Telecom handle. Outgoing admission precedes WebView microphone capture, but Mattermost signaling may already have started. Incoming calls accepted entirely in foreground use the media-entry registration path. Connected state is driven by the matching shared CallsSession. Audio endpoints use Telecom APIs (API 34+ CallEndpoint, API 28–33 legacy route mask). No separate AudioManager policy.
- A call-scoped microphone foreground service starts only from a visible Activity after microphone permission. No permanent service, new socket or polling for waiting messages. Active notification supports return and hangup; media disposal stops the service. Screen-off/minimize audio needs device acceptance; Activity destruction still ends the WebView/media session. Lock-screen screen is a private Activity showing only call controls; accept dismisses keyguard. Android 14+ special full-screen access has an explicit settings entry, with notification fallback.
- Call-card actions share PluginManager: Accept/Decline for pending invitation, Join for a continuing server post, Call back for completed DM/GM posts. Rejoin verifies the current call post before admission; channel-scoped REST/join operations remain non-atomic. Failed incoming answer resets the mobile pending-answer state so a retry is possible.

## B5.4 — presence on return to Quick

Physical-device report: after ten minutes with screen off, the remote desktop still showed the mobile user offline despite a green account indicator. Bidirectional chat messages arrive promptly after resume, suggesting that realtime transport is alive. The green account indicator denotes an authenticated account, not an automatic presence status. Quick had no input source for the existing UserActivityMonitor, unlike Widgets. Feed foreground touch, mouse, key and IME events into the shared monitor and discard previous local activity on deactivation, including the per-session throttle state. Resume alone is not evidence of input; the first real interaction triggers the existing automatic WebSocket presence heartbeat (manual=false). Preserve manually selected statuses, AccountManager's existing resume probe/reconnect and Backend ownership. No new heartbeat, forced reconnect, REST status override or background service. Explicit status changes not observed remotely are a separate unresolved symptom; verify actual server state and desktop status-change event if they persist. Device regression and CI pending.

## B5.5 — optional FCM delivery

Forward architecture decision (2026-12-13): [corporate push plan](corporate-push.md), #588. Organization-owned Firebase, no MatterLeast-operated relay, dynamic client configuration subject to feasibility tests; retain the existing operator build as fallback. The following implementation notes describe the existing legacy path, not the new target.

Implemented in #486, compile-tested on the previous revision 9cca53f (both standard and optional APK). The standard APK has no Firebase SDK or token registration.

On Android 15, the locally signed FCM build registered with the Mattermost 11.7 test server. After Android blocked background network access and the existing WebSocket disconnected, the lab DM call triggered an FCM notification. The running process regained network access and reconnected, then the call reached Telecom and Android started the incoming-call ringtone. This test covers an existing background process with a disconnected WebSocket. Verification from a terminated process remains open.

Operator setup:

1. Create a Firebase Android application for package `io.github.ri0n.matterleast`. Deploy a private Mattermost Push Proxy configured for that same Firebase project and configure the Mattermost server to use it. Keep service-account credentials only on the proxy.
2. Supply an Android resources XML with non-translatable strings `google_app_id`, `google_api_key`, `project_id`, `gcm_defaultSenderId` and `matterleast_push_server` (the exact HTTPS Mattermost installation URL, including any subpath). This is client configuration, not a service-account key.
3. For CI, store the XML as repository Actions secret `MATTERLEAST_FCM_RESOURCES_XML`, run Android debug APK manually with `firebase_apk=true` once the workflow is available to dispatch, and install the single signed FCM artifact. It uses the existing persistent project certificate. For local builds use a separate build directory, enable QtKeychain, and provide `-DMATTERLEAST_FCM_CONFIG=/path/to/resources.xml -DMATTERLEAST_FCM_GRADLE_TEMPLATE=/path/to/Qt/src/android/templates/build.gradle`. The Gradle overlay pins firebase-messaging 25.0.1.
4. Test notification permission denial/grant, authenticated registration, background message, tap after process death, clear push and duplicate realtime event. Test cold incoming calls with screen locked and unlocked, Accept, Decline, remote cancellation, expiry, other calls, lost network, token rotation and logout. Do not use Android force-stop as the normal process-death test: the platform can block subsequent push delivery after a force-stop.

The standard Mattermost proxy emits high-priority data messages and the `sub_type=calls` field. The receiver only accepts supported message/clear payloads and treats them as navigation hints; no payload credentials or message content are persisted. A bounded realtime dedup cache and one coalesced hint are best effort, not a durable exactly-once queue. The existing Backend attaches `android:<token>` through authenticated PUT /api/v4/users/sessions/device. One configured server and one catalog account on it are supported because the legacy payload sender_id identifies the author, not the recipient. The same accountIdentityKey normalization is used by both live and cold code. A single session registration replaces separate per-backend maps; asynchronous callbacks are fenced by generation. On recipient change, persist token ownership/fingerprint before attaching, delete old Firebase token and fetch a distinct replacement, or leave delivery disabled. Server-side unsubscribe of a suspended session remains open. Legacy payloads lack a cryptographic recipient claim; delayed delivery cannot be guaranteed exactly once. Do not expose tokens in logs. No automatic profile switching.

CI compiles an optional package with synthetic non-routable resources and checks its manifest; regular builds publish only the standard signed APK. Manual operator FCM builds publish only the signed FCM APK. Separate the Gradle package directories between variants while reusing native objects and dependency downloads. The new workflow and latest code changes need CI confirmation.

### Android private CA trust and sign-in retry

Private Mattermost deployments can use an Android user-installed CA. Qt 6.12 OpenSSL imports accepted issuers from Android's default TrustManagerFactory (QtNative.getSSLCertificates). The application network security config includes both system and user trust anchors, also in the FCM package and isolated verifier process. Hostname, certificate chain and expiry verification remain enabled; no TLS error bypass. Restart the app after CA installation so Qt reloads its certificate store. Device acceptance with the lab CA remains outstanding. The Quick sign-in form retains its in-memory password on failed requests; successful login or leaving the form destroys it without writing a password to QML settings.

## B5.6 — cold call verification and Telecom handoff

Qt 6.12 QtServiceBase/QtActivityBase do not support an in-process service-first runtime handoff. Use a private `:call_verifier` process with QAndroidService and explicit --cold-call-verifier entry point. It constructs no AccountManager, Backend, Storage, QML, WebSocket or media engine. Existing SessionTokenStore, account catalog, HTTPConnector and NetworkSessionContext supply read-only authenticated verification; the request restricts redirects to the same origin. Validate active profile/account, /users/me, DM/GM channel, membership and channel mute, recent matching call post/ID, dismissed state and user not already participating. Category mute is still checked only in warm runtime. One 12-second native deadline and 15-second service stop bound the operation. Java waits for JNI readiness; a warm push is routed directly to Qt only if an eligible authenticated session is ready. High-priority cold calls attempt the short foreground verification service; if Android denies launch, keep the generic hint. No background microphone.

The verifier returns only the nonce and verified call ID in an explicit private broadcast. The main process reports that invitation through the existing Telecom ConnectionService; its immutable cold action intents can open the normal Activity. FCM stores a bounded, expiring hint with matching user/channel/post/call identity; Qt restores the normal session, revalidates and adopts the existing Telecom handle before presenting or accepting. Both Open and Accept retain the nonce until the matching invitation arrives. Accept uses the common microphone permission and server answer path, never starts a new conference. Explicit Decline stops local presentation and best-effort reuses the verifier to recheck the exact call before the existing dismiss endpoint; service denial/network failure/process restart may prevent remote acknowledgement. A normal process restart, Android power policy, QtKeychain service access and lock-screen execution still require actual testing.

Existing RootNotificationPolicyTest and NetworkRequestTest cover wrong/stale/dismissed/already joined calls and preservation of the same-origin redirect policy. The mixed RTCD/GStreamer/WebView test verifies media, not the complete FCM-to-Telecom lifecycle. Latest changes are not yet device-tested.

## B5.7 — remaining acceptance and other transport

- [x] Standard native notification path, shared call-card actions, Telecom, call-scoped foreground audio and lock-screen controls implemented.
- [x] Optional FCM registration, token rotation, message navigation, best-effort dedup, cold verification and Telecom handoff implemented.
- [ ] Confirm the latest standard/optional APK and desktop CI; real Firebase server/proxy/device acceptance using one operator-configured APK.
- [ ] Full category-mute parity in the cold path; server-side unsubscribe on session suspension; recipient-aware multi-account delivery. No unsupported guarantee on force-stop or background execution.
- [ ] UnifiedPush is a separate end-to-end transport, not a substitute device ID for the standard Mattermost FCM proxy. It requires a Mattermost-compatible server relay with authenticated endpoint registration and safe Web Push delivery to the chosen distributor; do not ship a client-only connector, arbitrary endpoint forwarding or a second independent notification policy. See https://unifiedpush.org/developers/implementations/ and https://docs.mattermost.com/deployment-guide/mobile/mobile-faq. Keep it out of the already large FCM PR until the relay contract is selected.
- [ ] Outgoing ringback, video and process-independent media lifetime are separate calls work.

### Audit summary and acceptance

- Shared C++ invitation ownership: per-account/channel/post reconciliation is fenced against end/dismiss/replacement and retirement. Accept and Join retain the expected conference ID through connection. Failed answers allow retry; exact invitation timeout controls ringing.
- Android presentation and media: a single Telecom phase and media-token binding, foreground/background presentation reuse, token-scoped foreground service cleanup, shared incoming notification builder/channel including verified FCM fallback. The app does not maintain a second media session or permanent background network connection.
- Push ownership: single eligible Backend selection and shared WorkspaceLayout active-profile and server-origin lookup; ambiguous/inactive accounts cannot register. Token ownership, rotation and asynchronous registration are fenced. Cold verifier shares the Firebase configuration lookup and has a bounded read-only authenticated validation sequence (explicit Decline is the only mutation). Consumed hints expire or clear on retirement, and queued cold cleanup cannot end an already adopted Telecom handle.
- Existing fixtures cover active profile membership, normalized installation URLs, ambiguous origins, stale/wrong/dismissed/participating call state and same-origin redirect policy. No new test executable. Media integration does not validate Telecom/FCM.
- Last fully green revision: e3a1e58 (standard APK, synthetic FCM APK, desktop and media CI). ee95c89 failed to compile because Account.cpp still calls AccountManager::activeProfileAccountIds; restore the private forwarding method, without reintroducing the duplicated lookup. Final consolidation requires new CI.
- Remaining acceptance: actual operator-configured Firebase delivery, headless QtKeychain, cold Accept/Decline, lock screen, process death, platform audio/FGS, and account switching on hardware. Cold category-level mute and server-side unsubscribe on suspension are still open, as is recipient-aware multiple-account routing. The legacy channel-scoped GET/POST/join API is not atomic. Do not equate compile-only FCM checks with end-to-end delivery.


### Physical-device follow-up: silent incoming calls in background

Reported: foreground message banners work, but an incoming call produces no sound with the app minimized or screen off. Foreground message eligibility still uses the existing AccountNotifications implementation. The Android notification adapter previously applied POST_NOTIFICATIONS checks even to admitted self-managed CallStyle calls; allow the documented Android 13+ exemption only for the matching admitted Telecom invitation. Continue to respect blocked notification channels, the system ringtone and DND. Set FLAG_INSISTENT on incoming notifications to repeat the system ringtone until cancellation/timeout (or system dismissal); no new media player or background service. Add bounded, credential-free invitation, Telecom admission and notification-post diagnostics. Device acceptance pending: ordinary notifications denied/granted, minimized and screen off, notification posted but silent channel/ringer, and cancellation/answer. No guarantee when the process/socket is suspended and no configured push transport exists. A fix for permission gating and repeat ringing is not proof of the cause of the reported silence.

### Follow-up: foreground recovery after native presentation failure

A denied Telecom admission or failed native notification previously dispatched the ordinary Decline action, dismissing the live invitation on the Mattermost server even though the user had not declined. Separate local native presentation failure from explicit user rejection. Release the failed Android handle only; keep the existing AccountNotifications/MobileCalls invitation and original ringing deadline so foreground resume can ring and present it. Cold push rejection remains on its separate existing callback; active media hangup remains unchanged. This does not recover an invitation never received by Qt or restart an expired ringtone. Device acceptance pending.

### Incoming call delivery on Android 15

On the Android 15 test phone, the 7f3175e log shows the authenticated `call_start` entering Qt, Telecom admitting the self-managed call and the system transitioning the connection to RINGING. With full-screen access denied, the app omitted the full-screen intent, but still passed a CallStyle notification to `NotificationManager.notify`. Android threw an uncaught `IllegalArgumentException` from `onShowIncomingCallUi`, killed the process and disconnected Telecom. The invitation and ringtone were process-local. The new process had no invitation to resume, and the one-shot foreground discovery could run before an authenticated backend was registered. Neither the post-triggered lookup nor the foreground list repaired the failing presentation. On the Mattermost 11.7 lab, a real Alice → Bob DM call produced a complete `call_start` and both REST endpoints returned the expected active-call fields including sessions.

The admitted notification now includes its private full-screen intent even when Android 14+ special access is denied. Android decides whether to launch the call activity or present the heads-up notification. The plain notification with Accept and Decline is used when there is no admitted Telecom connection or CallStyle is unavailable. A rejected notification is a local presentation failure and keeps the pending live invitation in Qt. Keep the permission exemption for admitted self-managed CallStyle and the system ringtone settings. Remove the speculative post and foreground REST lookups from 7f3175e. Authenticated FCM hint reconciliation continues through the same invitation owner. See [Android full-screen intent limits](https://source.android.com/docs/core/permissions/fsi-limits).

Device acceptance on Android 15, Mattermost Team Edition 11.7.0, full-screen access denied and the Incoming calls channel audible:

- Signed baseline `7f3175e`: Alice's DM call reached Bob, Qt and Telecom. The Android notification exception killed MatterLeast before publication. The Android integration scenario failed on process death.
- Signed fix `829bbea6`: the same test passed after Home and with the screen off. The original process survived, Android posted on `incoming_calls`, and the notification's system event had `beep=1`. Returning to the app during the Home scenario removed the system notification and started the Qt audio player. The server hangup cleared the notification and stopped foreground playback.
- [Reproduction](../../tests/webrtc/README.md#android-incoming-call-delivery) uses the installed client, a real Mattermost Calls DM and Android system state. It covers delivery through the existing authenticated WebSocket. Cold FCM, full-screen Activity launch with special access granted, and other Android versions still need device acceptance.

## B5 follow-up — missed calls and DND
- Publish a silent, ordinary notification on the independent Missed calls channel when an authoritative server end closes a still-pending announced invitation. Reuse the existing account/channel mute eligibility and post navigation token; no Accept/Decline, no Telecom handle or ringtone. Explicit decline, local join, replacement, disconnect and session retirement are not missed calls. Duplicate end/post updates consume the same invitation only once.
- Respect Android DND, lockscreen settings, notification permission and channel settings. Do not bypass notification filters. This is process-local authenticated delivery; cold push missed-call history and acceptance on other devices need separate validation. CI and device checks pending: DND + missed, answered, declined, repeated end, tap, mute and screen off.

## APK self-update

Public stable, nightly and PR Android packages use
`MATTERLEAST_ENABLE_UPDATE_CHECKS=OFF` by default. Updates are managed by
F-Droid or the user's installation channel. Explicit ARM64 builds may enable
the existing updater using `-DMATTERLEAST_ENABLE_UPDATE_CHECKS=ON`. FCM builds
always omit it. Disabled packages omit the manifest permission, receiver,
C++ installer controller, Java installer class and update popup resource. CI scans the actual merged manifest, DEX and native libraries
for installer markers. It also rejects contacts permissions in the manifest.
The prebuilt Qt Core library contains generic contacts permission strings even
though MatterLeast neither declares nor requests those permissions.

Previously only the desktop Windows controller owned release transport. Extract the
bounded HTTPS fetch, trust checks, package hashing and version comparison first.
Keep scheduling, consent and the system installer in the Android frontend. Never
wake the device or require an account for a check. Keep APK bytes private and
verify the installed package identity before submitting a session. Test release
and nightly generation, invalid metadata, permission denial, cancelled installs,
resume and an actual same-key upgrade on device. Preserve all profile data.

The opt-in ARM64 updater checks on foreground entry and while active, at most once per
six hours per channel unless manually requested. Automatic downloads start on
unmetered Wi-Fi and monitor connectivity during transfer. Installation always
requires a tap. Android may require granting source access and tapping Install
again. The private cache is disposable on startup. The system installer owns
committed sessions. Stable uses the numeric version, nightly also compares the
immutable build ID because versionCode intentionally ignores the branch counter.
An older stable release cannot replace a newer nightly through this UI.
FCM and update-disabled builds omit the install permission and UI.
Host checks covered synthetic asynchronous download success, rejected metadata,
digest and size failures, channels, Java compilation and narrow popup layout.
Real-device confirmation, process death and store-to-APK upgrades remain pending.

### Upgrade integration
Verify signed manifests with Android SHA256withRSA because the bundled QCA
provider lacks RSA. Exercise the real AndroidUpdates, transfer, trust, settings and PackageInstaller
code in a small x86_64 Qt test package with a disposable application ID. Keep
test endpoints, keys and automatic button activation out of release targets.
Use a signed loopback feed shared with the Mac test. Only the initial APK may
be installed through adb. Drive the system confirmation on API 35 and check
the installed version, a fresh process and an option persisted by the first
version. Rejected manifests, tampered bytes, a different signer and cancellation
must leave the prior version installed. This does not exercise RuStore signing.

## Browser sign-in lifecycle

The Quick form previously accepted only a password or personal access token.
Reuse the desktop one-time code flow for SAML/OIDC and keep Qt local sockets
out of the mobile target. Prefer Android Auth Tab delivery, with a narrow
browser link fallback for the login/desktop path. Never persist the pending
state or accept unsolicited sign-ins after process death. The account manager
must verify any resulting session before saving an account. Check successful
return, cancellation, re-entry, mismatched origin/state, process death,
parallel app handlers and manual password/token fallback.

Start from Add account after the user finishes entering an HTTPS server.
A single SSO-only provider opens automatically. LDAP, email/password and
multiple providers keep explicit SSO buttons. No Kerberos cache is required
or read on Android. BrowserSso uses Mattermost's desktop_token protocol and
requires a server with users/login/desktop_token. It does not receive a
session via mmauth://. The existing account login validates the exchanged
token through users/me and applies the normal mirror and persistence rules.
Auth Tab returns via the activity result. Older browsers may present an
app chooser for mattermost://…/login/desktop. The explicit paste action
accepts the matching final URL only during a pending attempt. Never include
that URL in diagnostics. Cancel, leave the page or change server to discard
the attempt. After process death start again.

Isolated Qt checks covered provider choice, cancellation and editing on a
320-pixel form, and a simulated callback with a synthetic HTTPS server.
A cancelled return was ignored during a new attempt. The Android activity
compiled against API classes with test doubles for Qt and call integration.
Device acceptance remains open for browser routing, MFA and process death.
