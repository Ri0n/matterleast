# Calls provider architecture

## Boundary

MatterLeast's ordinary chat executable, Qt Widgets UI, Backend, and installed
native-plugin SDK do **not** depend on GStreamer. The Calls capability is
implemented by an optional native MatterLeast plugin loaded through the
existing PluginManager/PluginHost and QPluginLoader infrastructure. The
application owns one PluginManager independently of accounts and Backends.
AccountManager owns each Backend and resolves account IDs at the host boundary.

The public `plugins/api` interfaces are intentionally independent of media
engines and the internal `Backend`:

- `CallsProviderInterface` (IID `CallsProvider/2.0`): account-qualified start, join, leave, mute,
  apply server events, connection changes, and a by-value `CallsSnapshot`.
- `CallsHostAccessor` (IID `CallsHostAccessor/2.0`): injected before
  `PluginInterface::enable()`. The base plugin IID remains unchanged.
- `CallsHostInterface` (IID `CallsHost/2.0`): account-qualified identity, scoped
  authenticated Calls REST requests, sends to the existing authenticated
  sequenced Mattermost WebSocket, and state-change notifications.
- `CallsTypes.h`: state and participant descriptors using only QtCore types.

Clients use `PluginManager::callsAvailable()`, `callsSnapshot()`, and its
account-qualified call actions. A single provider currently supports only
one live call; its snapshot includes the owning account ID, and events and
connection status from other accounts are ignored. **Never retain** an interface pointer across a native plugin
disable/unload. The manager checks the enabled provider on each operation.

### Session ownership

A real provider may be discovered before login; it must not require a
credential or create media on `enable()`. The call may start only when the
specified account's Backend is authenticated. All Mattermost API authentication, cookies, TLS
configuration, reconnect handling, and network transport remain in the core.
The Calls host accepts only supported HTTP methods on official Calls plugin
paths below `plugins/com.mattermost.calls/` at the server root. An HTTP completion is
discarded when its QObject request context is destroyed. Importantly, its
plugin-owned `std::function` target is cleared synchronously before the
module unloads; merely testing a `QPointer` on a later response is not enough,
because the deferred callback's destructor could otherwise execute unloaded
plugin code. The provider receives forwarded Calls-specific
`custom_com.mattermost.calls_*` WebSocket events and backend connection
changes tagged with their account ID, not raw credentials. CallsHost routes
outgoing requests via AccountManager to the owning Backend and can resolve
conversation and participant names from that account's existing cache. Outgoing Calls actions use the same
authenticated WebSocket and the connector's existing sequence counter;
the plugin must not create an independent main Mattermost socket.

The provider owns the call state machine and must publish updated snapshots
through `CallsHostInterface::providerChanged()`. In particular, its
`PluginInterface::disable()` **must refuse** while it owns an active call,
a pending asynchronous operation, media callbacks, or UI objects that have not
been disconnected. `PluginHost::disableAndUnload()` respects such a refusal.

The GStreamer provider drives its Connecting, Connected, Leaving and Failed
transitions with server events and media callbacks. The fake test provider
completes transitions synchronously without speaking to a server.

### Incoming invitations
The core tracks live DM/GM invitations per account from the authenticated Calls
WebSocket while a Calls provider is available. Notification and invitation
identities are scoped to the originating account. The invitation binds one call ID to its
server-created `custom_calls` post. The chat card and desktop actions use the
same state. Decline in a DM uses the native Calls `/calls/{channel_id}/decline`
endpoint (verified in upstream v1.12.5 and v1.12.6, absent in v1.12.3).
It ends the waiting call on the server; group invitations only use
`dismiss-notification`. Only HTTP 404 triggers the compatibility fallback,
after a fresh same-call identity check. Older servers cannot notify the caller
of a decline via their dismiss endpoint. Accept and Decline verify the active
call ID before sending channel-scoped actions. A server end event or a new call in the channel cancels
an in-progress join of the previous invitation. The server takes a channel ID
for these actions, so the check and the action cannot be atomic.

Normal last-participant departure updates the original post with `end_at`,
which also clears the invitation in cold timelines. Explicit end, join,
disconnect, and plugin disable clear the corresponding local actions. Logout
leaves the media session and clears invitations before credentials are reset.
The application-scoped manager restores its per-Backend signal connections
after the session reset so the next login receives Calls events. Disabling a
Backend does not unload the native plugin or affect media for other accounts.

Incoming DM/GM calls in unmuted conversations ring locally for up to 30 seconds
and publish a passive desktop notification. Freedesktop notification servers
with action support show Accept and Decline. The basic tray fallback opens the
chat card on click. The card stays available while the invitation is pending.
Live invitations require a recent start event on the authenticated socket.

### Media engine

The optional `matterleast-calls-gstreamer` plugin owns the Calls protocol,
per-call participant model, and media engine. It uses GStreamer's native C API
from C++, with pipeline operations on an explicit GLib context and results
delivered to Qt through queued events. The public Calls plugin ABI uses Qt
types.

Before joining a call, the provider checks the ICE, DTLS and SCTP elements
that `webrtcbin` needs at runtime. On Gentoo, `media-plugins/gst-plugins-libnice`
supplies the `nicesrc` and `nicesink` elements required to create an RTP sink pad.

A Mattermost call uses one local `webrtcbin` peer connection connected to
RTCD's SFU and independently identified inbound tracks for each remote
participant. The validated isolated PoC with **three peers and a late third
join** is retained in draft PR #340. The provider must use the supported
Mattermost Calls REST/WebSocket protocol, **not** the PoC's internal RTCD
MessagePack control WebSocket.

An out-of-process media worker remains a possible hardening step if process
isolation is needed; it can be introduced behind `IMediaEngine` without
changing the Calls API or application-side UI.

## Debian / Ubuntu release design

Target **Ubuntu 24.04 LTS, distro GStreamer 1.24** first. GStreamer is optional
only if the distribution packages it separately:

- `matterleast`: main app, no `libgstreamer` dependency.
- `matterleast-calls-gstreamer`: native plugin and `Depends` on the matching
  MatterLeast build, `libgstreamer`, libnice, and GStreamer RTP/Opus/DTLS/
  SCTP/audio plugins. Use explicit runtime plugin dependencies in addition to
  `dpkg-shlibdeps` (which sees shared libraries but not registry-loaded
  plugins). Main package can `Suggests` the optional one.
- The plugin module lives in the **existing** multiarch MatterLeast plugin
  directory. Do not ship it inside the main DEB: the current
  `CPACK_DEBIAN_PACKAGE_SHLIBDEPS=ON` would otherwise make GStreamer
  mandatory for all installations.
- Keep the two-package setup verifiable in CI: install `matterleast` alone,
  confirm it starts without GStreamer, install the matching Calls package,
  verify the plugin and media capabilities, then disable the plugin and
  confirm the chat application remains fully functional.

Call-enabled DEB builds package the GStreamer module separately. The fake Calls
provider is compiled for tests only.

## Verification

`plugin-host-test` builds and loads a fake Calls provider with no multimedia
libraries and tests missing host, pre-login discovery, authenticated join,
mute, remote events, state notifications, refusal to unload a connected call,
leave, disable/unload, re-enable, connection-failure state, and cleanup.

The existing plugin SDK external smoke build, signed-plugin policies and
normal Qt 5/Qt 6 CI must remain green. The base plugin IID is unchanged;
the Calls-only provider, host and accessor IIDs use 2.0 because their C++ ABI
is incompatible with Calls 1.0.

## Whiteboard transport (design only)

Psi's collaborative drawing UI and document/operation model should remain
separate from XMPP/Jingle/SXE. MatterLeast can reuse the interaction and
presentation concepts, but must inject a transport adapter; merely adding
a GStreamer data channel is **not** a peer broadcast mechanism.

The official Mattermost RTCD service uses its existing `calls-dc` for RTC
signaling/metrics, with an explicit message-type decoder and a server-side
handler per data channel. The SFU does not forward arbitrary custom SCTP
messages to other call participants. Creating a second channel on the same
peer connection would also invoke its server-side data-channel handler;
it is not a supported, independent whiteboard lane.
Sources: https://github.com/mattermost/rtcd/blob/master/service/rtc/dc.go
and https://github.com/mattermost/rtcd/blob/master/service/rtc/dc/msg.go.

A practical first transport is an **optional, authenticated Mattermost
server-side extension**, relaying whiteboard operations over the established
Mattermost WebSocket mechanism. Only authorized participants in the given
call/channel may publish or subscribe. A late joiner should receive a
versioned document snapshot and then an ordered operation tail. Keep
cursor/pointer moves ephemeral and throttled; persist semantic drawing
operations (shapes, paths, deletes, undo metadata) with sequence/operation
IDs and bounded replay. Do not encode every mouse-move as a chat post.
Neither the current Calls provider nor RTCD should be modified until the
server capability and wire format are agreed.

The drawing widget should depend only on an interface such as
`IWhiteboardTransport` (send operation, receive operation, request snapshot,
connection state); a WebRTC DataChannel transport can be added later if
Calls/RTCD explicitly supports routing those messages to all participants.
Do not label server-relayed whiteboards as end-to-end encrypted.

## Android frontend port — implementation gates

Code audit (2026-12-05): `CallsHostInterface` and `CallsProviderInterface` already carry account-qualified transport and QtCore snapshots. `GstAudioEngine` uses QtGui QImage frames and a private GLib context; its media pipeline is separate from Widgets. However, `CallsPlugin.cpp` directly constructs `CallsWindow`, sends participant camera/speaking/hand/share states and video frames straight to it, and wires device controls directly to the engine. `CallsSnapshot` exposes neither these states nor video frames. The current provider target links Widgets and the top-level option explicitly rejects non-Linux builds. Enabling the existing module unchanged on Android is therefore not viable.

Next implementation sequence:
1. Move provider-owned participant/media state and controls behind a presentation-neutral capability; retain existing Widgets behavior and fake-provider lifecycle checks. No independent Quick transport or participant truth. Preserve CallsProvider/2.0 ABI or introduce a separately versioned media capability rather than silently adding virtual methods.
2. Cross-build against the pinned official GStreamer Android SDK (official [binary downloads](https://gstreamer.freedesktop.org/download/), [Android development documentation](https://gstreamer.freedesktop.org/documentation/installing/for-android-development.html)). Verify NDK compatibility and SDK plugin registration, libnice/ICE, DTLS, SCTP, RTP, Opus, VP8, Android audio and camera source availability on the actual arm64 package. Do not use host pkg-config paths or merely link Qt Multimedia's playback backend. Keep optional Calls-off APK working; determine packaged plugin registration/loading compatible with existing trust policy.
3. Expose current account-qualified Calls snapshot and controls in Quick, then device selection, camera/video frames and incoming invitations. Ask Android microphone/camera permissions only for explicit call/media actions; verify audio focus/routing and call teardown on disconnect. No background call guarantee or foreground service before the platform lifecycle policy is settled.
4. Add device acceptance for two real peers, mute/unmute, leave, permissions denied, camera on/off, switching accounts and pause/resume; preserve desktop Calls packaging test. No Android SDK/media execution has yet been verified.

## Android system WebView experiment (maintainer decision, 2026-12-05)

Supersedes the GStreamer Android SDK plan until proven otherwise. Keep the desktop GStreamer provider and account-qualified Calls host. The preferred Android candidate is the OS Chromium WebView's WebRTC stack; no QtWebEngine, bundled libwebrtc, GStreamer or AndroidX dependency. The first deliberately isolated device probe runs two local PeerConnections, real microphone and optional camera, complete SDP/ICE exchange, RTP counters, decoded video frames and a data-channel echo. It is not a Mattermost call and does not test the SFU, TURN or two-device interoperability. Entry: Channels hamburger → WebRTC diagnostic (temporary CMake option MATTERLEAST_ANDROID_RTC_PROBE). On Stop/Back/background, tear down local capture. Audio playback is muted until explicitly enabled to avoid feedback. The private Activity uses only bundled local assets via intercepted HTTPS origin, blocks all other resource requests and navigation, and grants only requested mic/camera resources after Android runtime permission checks. No JS interface or account credentials. See Android WebView local content and PermissionRequest documentation. A PASS requires both peers connected, bidirectional negotiation, actual audio RTP bytes and data-channel echo; video mode also requires decoded frames. Record actual WebView version and results. Next gate: introduce a media-engine boundary in the existing Calls provider, connect the WebView implementation through the existing authenticated SDP/ICE signaling to Mattermost SFU, and verify with a desktop peer; do not claim that interoperability based on loopback alone. Remove the temporary probe UI/manifest/assets after the media implementation is validated.

- Probe CI follow-up: host Menu.count includes the hidden diagnostic item; the existing smoke now checks it separately from search focus. Android packaging failed during Gradle buildscript dependency resolution (Maven Central HTTP 429), before javac. Restore Gradle cache across source edits; only Gradle configuration changes affect its key. No new Maven dependency was introduced. CI rerun pending.

- Automated WebView integration probe: dedicated temporary Android emulator workflow builds an x86-compatible Java-only APK from the actual RtcProbeActivity and production diagnostic assets (no Qt rebuild, no Gradle or extra test framework). Platform Instrumentation grants only via the test installation, executes both capture/loopback modes, checks actual RTP/data-channel/video PASS and closed peer connections/stopped tracks after Stop. Reports the system WebView version and logcat. The test manifest is isolated from the real APK; no exported debug Activity added. Emulated hardware is not physical-device or SFU interoperability validation. Remove this temporary harness with the diagnostic when the real media integration has coverage.

- Existing integration coverage to reuse: `tests/plugins/CallsGStreamerTest.cpp` tests the actual plugin through a fake host (including local Opus SDP); `.github/workflows/rtcd-webrtc-poc.yml` runs `tests/webrtc/rtcd_webrtcbin_poc.py` and `rtcd_conference_poc.py` against real RTCD, with late join and decoded audio checks. Extend that existing conference orchestration with a WebView participant after the media/signaling boundary is available, rather than adding another SFU/test server or copying the desktop protocol. The isolated emulator capability check is not a substitute. First emulator attempt failed before compilation because sdkmanager was not on PATH; explicitly install SDK tools/platform/build-tools with the standard setup action.

- Emulator run on Android API 35 / system WebView 124.0.6367.219 successfully installed and launched the actual probe. getUserMedia failed with NotReadableError (Could not start audio source); the emulator also logged failure to initialize its PulseAudio backend. Provision an isolated PulseAudio null sink and monitor source, enable host microphone input for that virtual source only, and retain full audio diagnostics. No capture bypass or weaker PASS criteria. Await rerun.

- Mixed conference plan: reuse the existing RTCD session codec/registration and conference orchestration. Charlie can be a system WebView participant, with Alice/Bob remaining the existing GStreamer participants. Test-only DevTools access via adb to the private WebView Activity is permitted only in the standalone instrumentation APK, never production; all RTCD protocol remains in the shared Python test wire client. Chromium logged `audio_manager_android.cc: Unable to select audio device` on the second emulator capture attempt; add the missing normal `MODIFY_AUDIO_SETTINGS` permission to both manifests/build targets. Capture success remains unverified.

- Existing `rtcd-webrtc-poc.yml` now runs the original desktop scenarios, then the same three-party conference orchestrator with Android as Charlie. Shared RTCD test wire client has one implementation of registration, MessagePack, authentication, join, SDP/ICE envelopes; only media backend differs. Mixed session IDs are distinct so SFU log checks cannot pass from the preceding desktop scenario. WebView uses actual getUserMedia, Opus RTP, DataChannel and per-track non-concealed samples emitted by its audio jitter buffer (>=9600 on each of two tracks); existing GStreamer peers still require independent decoded PCM buffers and original-stream continuity. No separate emulator workflow or automated duplicate loopback. Manual diagnostic remains for camera, device and permission checks. The CDP driver and standalone APK are test-only, not the production Android media engine or full Mattermost signaling integration. Mixed run passed on d04a8a7 (Android 35, WebView 124.0.6367.219; desktop and Android conference, actual SFU ingress for all three peers and capture teardown).

## Shared Calls session — first extraction

Move the existing account-qualified Mattermost Calls state machine from the desktop module into `sources/calls/CallsSession`. Internal `CallsMediaEngine` and factory select the platform implementation; the session retains raw ICE configuration and only the desktop factory translates TURN credentials into GStreamer URLs. Widget presentation subscribes to session signals; no Widgets, QML, GStreamer or Java dependency in the session. Existing CallsProvider/2.0 and native plugin metadata remain unchanged. Participant activity is still projected into frontend-specific view state; move authoritative non-frame activity state into the shared session in the next step. Android production engine and provider composition are not implemented by this extraction. Existing native plugin test remains the regression gate; no duplicate fixture added.

- Shared-session regression CI e22dbd6 passed native Calls, main CI and Android packaging. Mixed RTCD test exposed a pre-existing timing race: after the first server offer was answered, Charlie sent a publisher offer while RTCD was negotiating the second existing incoming track (`signaling conflict detected, ignoring offer`). Wait for both independent incoming tracks to be decoded before requesting publication in the controlled late-join scenario. This is a test ordering barrier, not a production glare solution; the production WebView engine must handle concurrent offers/rollback. No timeout extension or reduced media assertions. Rerun pending.

- Audio media engine asset: `rtc-probe/calls-media.js` is bundled and used directly by the mixed RTCD integration test, replacing its separate injected JS implementation. Initial offer includes Opus and SCTP (same policy as desktop), eliminating the late-join local publishing renegotiation for audio. Existing SFU offers are answered serially; mute changes the existing track and does not negotiate. Test-only CDP drives the bundled object with silent playback; application-side JNI bridge and UI still pending. The manual local video diagnostic remains separate until video support is implemented. Native/RTCD rerun required.

- Follow-up verification: the ordering-only fix 3b008f2 passed the mixed RTCD test. The subsequent bundled-engine run 0aac6591 failed before WebView joined because the existing GStreamer fixture created an SCTP-only initial offer concurrently with attaching its Opus sender. Dispatch negotiation-needed to the GLib owner loop, wait for the RTP sink caps and reuse the existing check tick if necessary; keep the mandatory Opus/SSRC and media assertions. The new single-stage WebView offer still requires a successful rerun.

## Android production audio bridge

The mixed initial-offer conference and all other CI passed on 5fac697. Reuse the actual bundled media asset and one secure WebView configuration for diagnostic and production pages. Production attaches a private, transparent audio-only WebView to the main Activity, never launches a second Activity or adds Mattermost HTTP/WebSocket credentials to JS. Java owns Android UI-thread creation/destruction; the native Qt engine forwards typed JSON commands, and the single local page posts typed events over JNI with a per-call token. SDP/ICE commands run in order, candidates generated during SDP are emitted afterwards. Reject external navigation/resources; only already-granted microphone permission is accepted in the production page. Capture is stopped and the renderer destroyed on teardown, error or Activity destruction; bounded fallback handles an unresponsive renderer. No permanent WebView, no polling stats in the production bridge. The C++ session releases failed media after callbacks return, without changing the public plugin ABI. Android audio only; camera/device routing and full application smoke/physical acceptance still pending. The composition root and QML entry point are the next part of this work.

- Android composition: `PluginManager::installBundledCallsProvider` accepts only an explicitly constructed built-in QObject implementing the existing lifecycle/host/provider interfaces, takes ownership and injects its normal CallsHost. No native library loading or signature-policy change. The extracted CallsSession implements those unchanged interfaces directly; desktop subclass no longer needs duplicate lifecycle/accessor forwarding. Android root registers the WebView factory before restoring accounts. MobileCalls projects session-keyed participant rows, authoritative speaking state is stored in CallsSession, requests Qt microphone permission before join, and calls the same manager for join/mute/leave. A Quick full-window audio call popup and return/leave banner are available from the conversation menu, Back minimizes rather than leaving. No background service: Hidden/Suspended ends a call; minimize within the app preserves it. Incoming ringing/answer UI, video and audio route selection remain outstanding. Production bridge and complete app not device-verified; existing CI must pass.

- Android media lifecycle: treat unexpected DataChannel closure/error and termination of the local microphone track as terminal media errors. Reject a capture without a live audio track, report only the first terminal error, and suppress error/connected notifications after local shutdown. The existing native error callback closes the per-call WebView. Normal local leave is not an error. Mixed RTCD regression CI pending; actual app failure/permission/routing behavior still needs device acceptance.

- Quick incoming presentation uses AccountNotifications' existing DM/GM eligibility, muted-channel policy and 30-second ringing state. MobileCalls holds only one process-local presentation target, clears it on call/session closure, requests microphone permission before invoking the shared answer API and reuses the desktop sound asset through Qt Multimedia. The safe-area call popup and minimized banner expose Accept/Decline. Further simultaneous invitations remain owned by PluginManager; no second incoming registry. This slice is foreground-only; native background notification actions, call-card actions and outgoing ringback remain separate tasks. Physical Android-to-desktop success reported; reverse-direction acceptance still requires testing.

- Call-card parity: distinguish pending invitation (Accept/Decline) from ongoing server post (Join call) and completed DM/GM post (Call back). Shared PluginManager action selection and admission; Widgets refresh on invitation/session/post edits, Quick projects the existing post end_at and requests microphone permission before dispatch. Join checks the live channel Calls API's post_id and call ID; callback checks no current active call exists. No per-card HTTP polling or second media/session owner. The channel-scoped join is not atomic with the preceding GET, as with invitation answer. Device and CI verification pending.

- Invitation audit: pending REST reconciliation is fenced per account/channel/post and invalidated by authoritative end/dismiss/replacement and session retirement. A single expected call identity spans both Accept and Join and is retained until Connected with the authoritative call ID, including when the original invitation no longer exists. On mismatched ID or end during negotiation, leave through the same provider. An observer-triggered leave invalidates subsequent state-projection callbacks. These checks reduce races but the channel-scoped server GET/join sequence is not an atomic server operation.

- Call-card display follow-up: keep the existing shared callback admission; label a completed own call “Call again” and a remote call “Call back”. In both frontends suppress redundant generic attachment/status rendering for call posts with a textual fallback, and hide the fallback while an actionable button is present. Keep a single textual status if no action can be offered (offline or busy). Native notification delivery failure must not dismiss an authenticated live invitation; explicit Decline retains server semantics. CI and device acceptance pending.

## Android video — first receive-side implementation (2026-12-06)

Maintain the existing CallsSession, single PeerConnection, account-scoped signaling, and desktop plugin ABI. The RTCD MessageTypeMediaMap decoder moves unchanged from the GStreamer plugin to sources/calls (original LGPL notice retained); the existing parser test continues to cover it. WebView passes only bounded binary media-map packets and sampled decoded video frames to Qt; the shared session maps MID to participant session ID. Quick renders the last frame on the participant tile and removes it on camera-off/track-end/participant removal. No WebView UI. Initial bridge deliberately caps CPU copies at 10 frames/s total and 640 px maximum edge, pauses sampling outside the foreground, and is not a final high-resolution renderer. No camera permission or publication enabled yet: implement sender pre-negotiation and the shared video_on acknowledgment gate next, followed by explicit camera permission, front/back switch, foreground-only camera capture and teardown. Extend the existing mixed RTCD conference test for both directions of VP8, camera off/on twice, and audio continuity; device acceptance remains mandatory. No claims of working video before these checks.

- Android sender implementation: reserve a VP8 sendrecv transceiver and stable MediaStream ID in the initial offer, with no camera track attached. Report capability only when the SDP actually contains that MSID. Capture begins only after explicit Qt camera permission, with a local preview; the sender stays detached until the existing shared video_on echo releases the gate. Switch front/back through the existing media device method, retaining sender identity. On Hidden/Suspended, invalidate pending capture, stop the camera and detach sender; no automatic camera restart or camera foreground service. Camera failures remain nonfatal to audio. CI/device negotiation and repeated toggle verification pending; no claim that Chromium's reserved MSID is accepted by RTCD yet.

- Mixed RTCD integration extended in place: GStreamer synthetic VP8 plus Android emulator camera, decoded video in both directions, repeated camera publication and fresh Opus continuity. The internal RTCD test observes stream registration before allowing first RTP. This is not physical-device validation; CI must establish interoperability.

- Tighten camera test: require capture confirmation, zero outgoing video RTP before authorization, stop capture and wait for a decoded-frame gap before reopening, verify the camera switch callback and post-restart decoded buffers. Guard stale permission callbacks by account/channel/call identity. CI pending.

- Desktop device acceptance on Mattermost 12.1.1: enabling Android camera reportedly terminates the desktop call with a generic GStreamer resource error. Root cause unconfirmed; log the bus source path, error domain/code and debug detail plus incoming RTP pad caps and link status. The mixed RTCD probe uses a separate GStreamer harness and does not establish that the production desktop receive pipeline works. Do not change negotiation or suppress bus errors until the failing element is identified.

- RTCD v1.2.6 (bundled with Calls v1.12.6 in Mattermost 12.1.1) has a sender identity bug in service/rtc/session.go sendMediaMapping: SenderID is the receiver's s.cfg.SessionID. Forwarded SDP uses the actual source session as StreamID and a video_<source session>_<8 chars> track ID (service/rtc/sfu.go, utils.go). Resolve video MID from validated remote SDP first, discard self-referential remote DC mappings, retain DC mapping as fallback for other servers. Shared for Android and desktop. Added parser fixture and first decoded frame diagnostics. Actual device acceptance pending; the earlier resource error remains a separate unconfirmed failure.

- Extend the existing native CallsGStreamerTest with a live RTCD 1.2.6 scenario: real production plugin, GstAudioEngine, CallsSession and CallsWindow, existing Python GStreamer synthetic publisher, test-only relay for internal RTCD signaling. Assert a changing decoded pixmap in the remote session's tile, no local preview misattribution, camera-off hides the tile and fresh remote decoded Opus continues. The Mattermost event envelope is synthesized by FakeCallsHost, not a complete Mattermost server integration. Existing mixed Android transport probe retained. CI and pre-fix failure reproduction pending.

- Native integration failed on 26c50c3: RTCD log shows an unsolicited desktop local offer conflicts with the next RTCD track offer; an unregistered standby video track also appeared before camera activation. Native media now creates one initial offer (all local send tracks are preallocated), serializes remote offers, waits for successful local/remote SDP promise replies including the error field, and gates both RTP buffers and buffer lists at the final VP8 output, before webrtcbin. Standby caps still prime the initial SDP. Reuse the same live test; confirmation pending.

## Mobile call presentation

- Equal-size icon controls, evenly distributed in the available width; incoming Accept and Decline separated into opposite halves. DM features the remote participant with local picture-in-picture. Groups keep stable camera-first ordering and highlight server-reported voice activity without rearranging tiles on every voice event. Screen sharing events prioritize the presenter; actual screen video is not yet decoded/routed as a separate track, so the UI explicitly labels that limitation. No transport changes in this presentation branch.
- RTCD 1.2.6 uses bandwidth estimation/TWCC and h/l simulcast selection for screen sharing (service/rtc/simulcast.go); dynamic layer switching is screen-only, not per-camera viewport selection. No documented client message for requested tile dimensions. Do not send invented signaling; measure decoding/bridge costs, then evaluate upstream per-video-layer subscription API and simulcast support separately.

- Camera switching is an overlay on the local tile, not a separate full-width control row. Offscreen participant items do not paint, but this is only a client rendering optimization: RTP subscription, decoding and JS/JNI frame delivery are unchanged.

- Mobile presentation visibility is propagated through the internal media boundary. A closed/minimized call popup or inactive Activity disables WebView canvas/JPEG sampling and rejects already queued image payloads before JPEG decoding; frame-clear events still pass. Initial engine startup respects visibility. This is local presentation only: camera, RTP, decoder and audio lifetimes are unchanged. The mixed WebView probe now requires no copied frames during a one-second pause and fresh video after resume.

## Late VP8 receive recovery

- Device retest after #490/#491: remote video SDP identifies the correct source and the VP8 pad is linked, but no first decoded RGB frame is reported. This does not prove a mapping/UI failure or that a complete keyframe reached the decoder. Configure incoming VP8 depayloader to request/wait for keyframes after loss; disable preroll on the optional incoming appsink and synchronize the dynamically added chain downstream-first. One-shot stage diagnostics distinguish RTP arrival, complete VP8 access unit, decoded raw frame and RGB copy; no full caps containing ICE credentials. The existing native integration publisher uses a long GOP to exercise keyframe recovery instead of relying on a keyframe each second. Root cause and device fix remain unconfirmed until CI/device retest; PipeWire capture and screen timeout are separate #495/#494.

- Long-GOP native test now reproduces the device symptom: incoming RTP reaches the queue, but no complete VP8 access unit is emitted and RTCD logs no PLI. GStreamer 1.24 rtpmanager selects FIR when a force-key-unit request has all-headers=true and both FIR/PLI were negotiated; RTCD 1.2.6 handleSenderRTCP forwards only PLI. Convert VP8 depayloader recovery requests to non-FIR force-key-unit events at its upstream sink pad. Keep negotiated SDP and the long-GOP regression unchanged. Verification pending.

- Confirmed long-GOP production test passes with PLI; RTCD receives and forwards it and the actual desktop participant tile renders changing decoded frames. Physical retest remains necessary.
- #495: a camera child posting GST_MESSAGE_ERROR formerly triggered fatal Calls shutdown. Mark live source roots before startup, route only their descendant errors to the GLib worker, discard stale errors by retained source identity, close video RTP gate and restore standby while preserving the peer connection. Test injects a nested GStreamer identity error in the existing native scenario and asserts continuing remote video and audio. This isolates failure; PipeWire format negotiation on the physical camera remains unverified.

- Physical desktop report: PipeWire auto-selection fails with EINVAL; the same camera succeeds with V4L2 and selects 800x600 YUY2 at 20 fps. Replace autovideosrc with an enumerated device (prefer V4L2 for the Linux default, expose PipeWire separately), and adapt the PsiMedia capture-mode policy independently: inspect full caps, choose supported geometry/cadence and raw/JPEG/H264 decoder path, avoid copying memory/driver metadata, leave PipeWire raw ranges unfixed. Do not force global GStreamer ranks. Encode square pixels at 640x360 with aspect-preserving borders; preserve the existing sender and nonfatal camera recovery. The existing native RTCD test now checks a synthetic 4:3 white local preview for black side borders. Physical PipeWire behavior and actual CI results are pending; no automatic provider retry or first-frame admission change in this patch.

- Physical retest: desktop-to-Android and Android-to-desktop video are confirmed by maintainer; PipeWire now captures MJPEG at 640x480/20 fps, but local preview and transmitted image remain stretched. videoscale reports "Can't calculate borders" despite square output caps. A local GStreamer synthetic MJPEG pipeline reproduces that warning and loss of borders with an overflowing input PAR (2147483647/1); normalizing decoded camera MJPEG PAR to 1/1 restores black side borders. Actual physical PAR was not logged, so this is a reproduced failure class, not a confirmed exact camera PAR. Add a metadata-only capssetter for MJPEG capture, log actual decoded caps, and exercise the real MJPEG bin in the existing native regression with malformed metadata. Valid non-square RAW/H264 capture metadata is untouched; MJPEG webcam square pixels are assumed. CI and physical retest pending.

- Physical retest after MJPEG PAR normalization: maintainer reports correct desktop camera geometry, but Android local preview flickers on consecutive frames. The model already updates only VideoFrame, without a per-frame reset. Replace the painted item with a backend-created scene graph image node: update its texture during synchronization, preserve aspect fit, retain the previous texture until a replacement exists, and emit readyChanged only on null/non-null transitions. No changes to WebView transport or the desktop renderer. Extend Quick smoke with actual item grabs across distinct frames, transparent margins and readiness transitions; physical flicker cannot be established by offscreen smoke alone. CI/device verification pending.

- Replace the intermediate custom scene graph implementation (host pixel-grab smoke failed) with Qt Multimedia VideoOutput and its QVideoSink, as agreed with the maintainer. Qt 6.8 is already the Quick minimum and Multimedia is already required. A nonvisual adapter only converts the current QImage to QVideoFrame and signals readiness on null/non-null transitions; the built-in output owns rendering and aspect fit. No new dependencies, media transport changes or custom texture ownership. Explicit empty frames clear the sink, transient gaps do not. Existing Quick smoke checks actual sink frame replacement, contentRect and readiness/clear transitions rather than pixel grabs on the software/offscreen host. Device flicker still requires Android retest.

### Remote call completion

Upstream Calls v1.12.5+ writes `props.call_status` (`declined`, `no_answer`,
`ended`, or `canceled_by_caller`) and `end_at` to the exact custom_calls post,
then publishes channel-scoped `call_end`. The host forwards only terminal
call-post metadata to the provider. Both native and Android providers use the
shared CallsSession to match the post ID learned from the authoritative
call_state, disconnect media immediately, and retain the result until the user
closes the call window. No plugin ABI layout changes, no polling, and no
inference of decline from a disconnect. A channel-only call_end (without a
matching post update) triggers a single generation-fenced GET to check that
the known call is no longer active; it reports Call ended, not Call declined.
An exact late post update may refine the terminal status. Terminal sessions
cannot be resurrected by reconnect or late signaling. The channel-scoped
GET/action sequence is not atomic; failures other than unsupported route do
not trigger another mutation.

References: upstream mattermost-plugin-calls v1.12.6 server/api.go,
server/api_router.go, server/plugin.go and server/dm_timer.go.

Physical Android acceptance of #569 showed a transport failure instead of the
remote call result. Preserve the creator's call_start identity independently
of call_state; match terminal post metadata using its own channel_id when the
broadcast omits it. On exceptional media failure or confirmed channel end,
perform one generation-fenced GET of the exact known call post, with a bounded
request timeout. The host accepts only a syntactically valid post ID and
returns filtered custom_calls metadata, never message bodies. No polling and
no inference from the media error text. The existing native provider test now
loses both terminal WS events and requires the HTTP-confirmed outcome. Device
retest and CI remain pending.

Decline-result UX: both frontends keep a single prominent terminal outcome,
remove inactive media controls and offer Call again only on confirmed decline.
The shared session retains a typed decline flag rather than testing translated
strings. Retry is explicit, generation-fenced, and checks the original
account/channel for another active call before a new start. The Android
presentation rechecks microphone permission. Group decline still dismisses
only the local notification; public channels do not enter DM invitation
admission. Sound-on-confirmed-decline is tracked in #516, not implemented here.
Host widget and Quick control tests extended; physical UI and CI pending.

Repeated-call admission: a retained terminal result does not reserve the call
slot. The shared manager retires it before arming a new expected join, and the
provider also accepts direct new-call requests from a terminal state. Android
replaces an old result with the new incoming presentation. Active and Leaving
sessions still block new admission. Foreground Android ringing uses the native
incoming-call channel sound and ring stream via RingtoneManager, with a bounded
lifetime and explicit stops on answer, dismissal, expiry and backgrounding.
Silent/vibrate, zero volume, blocked/silent channel and DND suppress this local
player; background notifications retain their existing OS-owned sound. The
foreground priority-DND policy is deliberately conservative. No extra player
or custom ringtone asset is needed on Android. Device verification pending.

Rapid redial: upstream Calls v1.12.6 emits channel-only call_end and can defer
RTC session closure for five seconds; its in-process RTC server closes by
connection ID. The shared Mattermost WS connection may be reused on redial.
Treat a channel-only end as a reconciliation trigger, never immediate
cancellation of a pending invitation/expected join. Match the captured call
identity after the GET; exact post events remain immediate. The provider
holds a six-second retirement deadline for the old connection after server
completion (not for unrelated accounts or a fresh connection), deferring
only the new join action. Before sending it, ignore old socket events and
never send leave/reconnect for an unsent join. Deferred actions are fenced by
session generation. This is a bounded compatibility workaround, not a server
acknowledgment of RTC teardown. Tests cover the end decision, rapid retry and
cancel before join. Physical two-client verification still required.

## Foreground call screen timeout (#494)

Quick requests Android's window-level `FLAG_KEEP_SCREEN_ON` only for the visible active call popup while the application is foreground. Ringing-only invitations and finished/failed call cards do not request it. Minimizing the call, finishing, or backgrounding releases it; the Activity additionally gates queued requests on its resumed lifecycle and clears the flag on pause/destruction. No partial wake lock, power/lock-screen override, background microphone change, or automatic camera restart is introduced. The same visible/foreground-call gate also permits `PROXIMITY_SCREEN_OFF_WAKE_LOCK` only for a connected Telecom call with a confirmed earpiece route. On API 34+ use CallEndpoint.TYPE_EARPIECE; on older devices use CallAudioState.ROUTE_EARPIECE. Unknown or unsupported routes/sensors leave proximity disabled. The Activity owns a non-reference-counted lock, observes route and phase changes only while resumed via a weak observer, and releases immediately on route change, call end, popup minimize, pause or destruction. Late callbacks from replaced Telecom connections cannot acquire the lock. Android handles display blanking and touch suppression; no manual sensor listener or touch interception. The manifest adds the normal WAKE_LOCK permission, not a partial CPU wake lock. Physical acceptance: set a short screen timeout, verify audio/video with speaker and earpiece, cover/uncover proximity sensor, switch speaker/wired/Bluetooth, minimize/end while covered, lock intentionally, resume, and check no wake lock remains. Verify on API 28–33 and 34+ when devices are available. The existing privacy rule for intentional screen lock remains. Quick smoke exercises the real popup/application binding with a synthetic call model; Android build and physical timeout/lock/minimize checks remain necessary.

## Screen sharing — transport and capture design

RTCD v1.2.6 forwards camera and screen with distinct `video_<session>_<suffix>`
and `screen_<session>_<suffix>` track IDs and the same session stream ID.
The shared CallsSession separates SDP MID maps and frame signals, and only
routes screen frames for the server-confirmed presenter. Stop and participant
leave invalidate the presenter. The receive path now includes a separate desktop aspect-fit stage and the
existing Quick featured tile, with independent screen and camera frame caches.
Receiving screen video does not require EnableVideo. Android preserves up to
1280 pixels on the longest screen edge within the existing JPEG payload
budget; camera frames remain capped at 640. Physical interop and CI remain
unverified. Outgoing capture is not yet wired.

Outgoing: same peer connection, independent screen MSID/SSRC, honor
AllowScreenSharing and single-presenter ownership. Calls v1.12.6 client.ts
sends screen_on with JSON-string data containing screenStreamID before adding
the track; RTCD service/rtc/sfu.go classifies on first RTP. Gate publication
until the server echo and verify repeated share/stop and host_screen_off.
Reuse PsiMedia X11/XRandR, Wayland ScreenCast portal/PipeWire, Windows DXGI/WGC,
and macOS ScreenCaptureKit source/permission/lease implementation and Psi's
Displays/Windows thumbnail picker. Preserve license notices and LGPL plugin
boundary; extract a reusable capture component instead of duplicating native
capture or linking a second RTP session. Low-latency VP8 with bounded raw
queues, independent screen and camera states, quiesce on revocation/hangup.

Android WebView has no getDisplayMedia (Chromium's web-exposed API exclusion
list). Native MediaProjection with system consent and a mediaProjection typed
foreground service owns one VirtualDisplay per grant and its stop callback.
A bounded native-to-WebView bridge into canvas.captureStream is an experiment
requiring real-device performance measurements; otherwise migrate the entire
call to native WebRTC. No separate peer connection, no system audio in the
initial scope, no automatic capture restart. Keep sharing while switching apps
and stop on OS revocation, user stop, call teardown or failure.

Desktop outgoing implementation: the optional Linux Calls module consumes
PsiMedia's pinned native capture/context sources (X11/XRandR and Wayland
ScreenCast portal) and adapts Psi's display/window picker, retaining their
GPL/LGPL notices. No PsiMedia RTP stack is linked. CallsSession owns the
screen-on echo gate and cancellation. Each share creates a new GStreamer
VP8 sender (1280x720, 15 fps, 1.8 Mbit/s initially) and negotiates a distinct
MSID/SSRC. Closing the permission context synchronously quiesces the screen
branch on the GLib worker. The existing real RTCD integration test exercises
two synthetic screen shares, checking remote decoded frames and the gate
before the server echo. CI and device interop are still pending. Windows/macOS
Calls plugin support is not enabled by the current Linux-only build option.

Android outgoing prototype: explicit MediaProjection system consent per share,
non-exported foreground service of type mediaProjection, one VirtualDisplay per
grant, resize callback and stop on system revocation. Frame acquisition uses
acquireLatestImage and at most one unacknowledged JPEG (1280 longest edge, up
to 8 FPS). JPEG is delivered only to the existing trusted local WebView;
Canvas.captureStream(0) and requestFrame feed a distinct VP8 sender on the
existing PeerConnection, attaching the track only after screen_on echo.
No recording, disk frame cache, system audio or second connection. End and
cancel fence native and JS work by request identity. This is not zero-copy:
physical background delivery, battery/CPU, rotation and device support must
be measured before declaring the feature complete. Android platform contract:
https://developer.android.com/media/grow/media-projection .
