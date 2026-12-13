# Corporate push delivery

Status: agreed architecture, implementation and acceptance pending. Tracking issue [#588](https://github.com/Ri0n/matterleast/issues/588); related store publication [#585](https://github.com/Ri0n/matterleast/issues/585). Existing Android lifecycle and notification contracts: [B5](b5-mobile-lifecycle.md). This document is the forward plan, not a claim of delivered functionality.

## Maintainer decisions

- No MatterLeast-operated public push relay, shared Firebase service-account key, or hosted service holding corporate Mattermost sessions. No dependency on the official Mattermost push project's identity or credentials.
- The organization owns its Firebase project, credentials, server-side plugin and deployment policy. The server plugin delivers directly to FCM; only Google is an external delivery provider in this mode. Firebase is not appropriate for organizations that prohibit this external connection.
- Prefer a single public Android APK with Firebase client configuration discovered at runtime from an authenticated, compatible server plugin. Corporate APKs with build-time configuration, extra trust anchors and optionally organization-owned signing remain a supported fallback. No private signing or service-account keys inside an APK.
- Keep the standard client useful on unchanged servers. Push is optional; missing/disabled/incompatible plugin means ordinary authenticated WebSocket notifications while connected, without an unsupported background-delivery promise. No mandatory persistent foreground service, proxy change or license bypass.
- Preserve a Firebase-free build path. Direct UnifiedPush is a later, independent transport for deployments and devices that need it; do not make it a prerequisite for the first FCM experiment.

## Baseline and evidence

B5 documents the existing opt-in FCM implementation (#486): Java receiver and token management, Qt AndroidPush adapter, cold call verifier, Telecom presentation, existing session and navigation ownership, and operator-configured private Mattermost push proxy. The ordinary APK currently excludes the SDK. The existing lab Firebase project and proxy have already been configured; reuse the lab, not a new project. On Android 15 a DM call delivered through FCM when background networking had disconnected the running client's WebSocket; reconnection then allowed verified Telecom ringing. This is evidence of background delivery, not of reception in a terminated process. The historical binding of one configured HTTPS server/one recipient, legacy payload and token rotation constraints remain in effect until replaced and tested.

Server source inspection (Mattermost v12.1.1): [hook dispatch](https://github.com/mattermost/mattermost/blob/v12.1.1/server/channels/app/notification_push.go#L95-L224) precedes selection of mobile sessions and population of per-device DeviceId. The hook can also reject a notification globally. Ordinary notification eligibility is checked before it, including the server's push-enabled configuration ([notification.go](https://github.com/mattermost/mattermost/blob/v12.1.1/server/channels/app/notification.go)). [Calls v1.11.0](https://github.com/mattermost/mattermost-plugin-calls/blob/v1.11.0/server/push_notifications.go) has its own hook and emits special DM/GM call notifications. Hook order and whether a side effect could occur before a later plugin rejects the notification are material. The session API [validates supported device platforms](https://github.com/mattermost/mattermost/blob/v12.1.1/server/public/model/session.go); an invented prefix is not a supported registration mechanism. Do not infer eligibility or delivery from the existence of a hook.

## Target topology

```mermaid
flowchart LR
    subgraph Corp["Corporate infrastructure"]
        MM["Mattermost"]
        P["MatterLeast push plugin"]
        K["Organization-owned FCM credentials"]
        MM --> P
        K --> P
    end
    P -->|"minimal authenticated-provider data message"| F["Organization Firebase project / FCM"]
    F --> A["MatterLeast Android"]
    A -->|"existing authenticated HTTPS session: config, registration, verification, content"| MM
    MM -->|"unchanged official delivery, if configured"| O["Official push proxy"]
```

The plugin is the gateway. There is no MatterLeast-operated hop. Keep the existing official proxy path independent and unchanged. The plugin receives only server-authorized events and queues delivery to its own registered devices. Direct FCM credentials stay within the organization's server-side secret management; use least privilege for sending, separate test/production projects where appropriate, support rotation and redacted errors. Only public client options (application ID, project ID, sender ID, API key and other required non-secret options) may be returned to the client; API keys are not authorization to send FCM messages. Do not expose service-account JSON, access tokens, private keys or Mattermost session tokens.

## P0 — feasibility gates (before production design/code)

### P0a: runtime Firebase configuration

Firebase supports constructing FirebaseApp from FirebaseOptions ([Android initialization](https://firebase.google.com/docs/reference/android/com/google/firebase/FirebaseApp), [multiple projects](https://firebase.google.com/docs/projects/multiprojects)). This does not prove that Firebase Messaging supports arbitrary named apps, late initialization, token callbacks or cold reception for each project in the installed SDK. Inspect the pinned SDK and test on real Android hardware:

- Initialize from authenticated runtime options with no embedded default project, auto-init/analytics disabled until opt-in, and no placeholder credentials in the shipped APK. Verify token acquisition, direct delivery, rotation, restart, reboot, normal OS process death (not force-stop), background arrival before Qt initialization, restore of the required options and logout/reconfiguration. Identify what must be initialized before FirebaseMessagingService runs and how; do not rely on the Activity being started. Verify no analytics/automatic registration prior to consent.
- Verify supported public APIs for more than one FirebaseApp / FCM project and simultaneously registered accounts. Test two distinct controlled projects and account switches without cross-delivery. Reuse current project first; a second isolated test project is needed only for this matrix. Do not assume named-app support or use private SDK internals.
- If multi-project Messaging is unsupported or unreliable, choose one explicit active Firebase project per installation, potentially multiple accounts within that project only when routing is proven. Disabling or changing project must retire old local bindings, unregister server-side when possible and fence stale deliveries. Other accounts retain ordinary connected notifications. If even one-project runtime initialization or cold reception is unreliable, retain the operator-configured corporate build (resources provided at build time).
- Capture a reproducible pass/fail matrix with SDK/version, Android version, warm/cold state and actual delivery result. Compile-only tests do not satisfy this gate.

### P0b: server event probe

Implement a minimal read-only Go plugin probe in a lab branch, no network delivery or notification changes. Only aggregate/synthetic diagnostics; no post contents, real identities, tokens or secrets in logs or repository. Test target server versions including 12.1.1 and Calls 1.11.0; use existing lab and synthetic accounts.

- Verify ordinary posts, DM/GM, mentions, followed threads, clear/read, call subtype and end/cancellation semantics; with no native mobile session, official session only and both clients.
- Check user push preferences, mute/DND, online/offline conditions, category policy, server push enabled/disabled, plugin ordering/rejection and Calls-generated pushes. Determine whether a hook side effect can run for an event subsequently suppressed by another plugin, and whether there is a supported authoritative post-filter event source.
- Preserve official behavior; never reject or modify the original notification as a routing trick. Do not use fake device registrations to force the hook. If hook-only dispatch cannot preserve suppression semantics or provide necessary events, explicitly decide a supported alternate integration or constrain feature scope; no silent duplicate policy, no undocumented server patch, and no promise of working when server push is disabled.
- Record the supported version/configuration matrix and delivery semantics before advancing. Decide plugin repository/layout, supported Mattermost versions and license after the probe; favor a small independently deployable open-source Go plugin, not a second central infrastructure stack.

## P1 — server plugin (conditional on P0)

- Versioned capability/configuration API authenticated through the actual Mattermost session and scoped to the installation. No automatic configuration from an arbitrary push payload or unauthenticated origin. Offer only the public Firebase options for this server and declared transport capability. User/admin opt-in; explicit disabled/incompatible reason.
- Private per-installation/account/session registration (independent of official mobile DeviceId) bound to the authenticated user and server origin. Idempotent register/renew/unregister, expiration and revocation on logout/session retirement/deactivation, bounded state; no trust in caller-supplied recipient identity. Avoid storing Mattermost bearer credentials. Define a real validation and cleanup contract for server-side revocation, including offline clients and PAT sessions, before implementing it.
- Minimize provider payload: opaque per-registration route and event IDs, event kind/expiry, enough verified information for existing post/call resolution, no message text, sender/channel names, credentials or server URLs. Prefer authenticated/encrypted hints where the verified protocol warrants it; exact schema, key distribution and replay protection are design decisions, not yet implemented. Even minimal FCM delivery exposes timing, routing metadata and provider-visible fields; do not claim complete internal or end-to-end encrypted messaging. The client reauthorizes content and navigation directly with Mattermost. Prefer a generic local notification when the server cannot be reached.
- Async bounded queue with explicit expiry (especially incoming calls), backpressure, deduplication, limited retries and invalid-token removal; no network I/O on the hook's critical path. No dropped event should be represented as guaranteed delivery. Respect clustering/lifecycle and duplicate hooks; measure overhead and decide durable queue requirements only if needed. Keep official proxy and notification policy intact.
- Direct FCM HTTP v1 transport with organization credentials, authenticated endpoint and no public unauthenticated send API; validate provider response, permission failure and rotation. Never bundle secrets in plugin distribution, client artifacts, sample configuration or diagnostic export. Administrator documentation describes secret storage/access and outbound firewall requirements. Preserve the existing stock private proxy configuration as a separate legacy mode.

## P2 — Android integration

Reuse Account/Backend and shared notification policy, AndroidPush/Java receiver, session token store, AndroidColdCallVerifier, Telecom and AppNavigationService. No duplicated account lifecycle, media pipeline or permanent socket owner. Transport-specific code belongs in Android adapters, not shared widgets/presentation.

- Discover compatible plugin only on an authenticated server, show supported/disabled/error status and opt-in controls, initialize the supported project configuration from P0, store only necessary non-secret options and exact recipient/registration mappings. Validate same-origin TLS, including existing user/extra CA behavior; never bypass certificate checks or silently follow another origin.
- Fence every asynchronous registration, token refresh, push and navigation by server/account/session/registration generation. A Firebase installation token alone cannot identify a Mattermost user. Bind server-side and local route; stale tokens and inactive profiles may not navigate or ring. Do not switch active profile silently. Preserve normal shared mute/read policy; explicitly document and test any cold-path limitation.
- Incoming payload is a hint, not authority. For messages revalidate authenticated account and target, respect private notification presentation, reconcile read/clear and WebSocket duplicates. For calls reuse existing authenticated active-call verification and Telecom admission, expiry, cancellation, one-shot Accept/Decline. No automatic call join or background microphone. Process death, locked device and unavailable credentials/server must fail safely.
- Packaging: public FCM-capable builds only after the runtime gate, preserve operator build and extra CA support, maintain package/signature continuity for store updates. Organization-owned signing is a separate distribution/update channel. Keep default Firebase-free option; no proprietary SDK in F-Droid recipe. Update privacy disclosures to reflect actual configurable data flows and Google dependency; do not imply automatic support on arbitrary servers.

## P3 — acceptance and tests

Reuse existing lab, integration/notification fixtures and physical Android device. Add focused tests for actual contracts, not a large parallel test system. Synthetic inputs only, no deployment identifiers or credentials in source or CI artifacts.

| Area | Required acceptance |
| --- | --- |
| Authentication and ownership | Wrong account/server, expired or revoked session, logout offline/online, permission denial/re-enable, profile switch, token replacement and stale hints |
| Coexistence | Official client delivery unchanged, no plugin, disabled/incompatible plugin, no native device session, both client types, supported server/Calls versions |
| Messages | DM/GM, mentions, followed threads, muted/DND, duplicate realtime/push, read/clear, tap exact account, invalid target, unreachable server |
| Calls | Existing background process, disconnected socket, OS-terminated process, locked/unlocked display, accept/decline/end/expiry, already joined/dismissed, no duplicate ring/media |
| Transport | Runtime config restart, project change, multi-project if supported, token rotation, FCM provider error, rate/backpressure, plugin restart/cluster |
| Deployment | Private CA/VPN, no Google services, revoked credentials, no secret leakage in API/logs/artifacts, measured background power and notification timing |

Normal Android OS process death is distinct from user force-stop, after which Android may prevent delivery until the app is reopened. Doze, DND, network access, notification permission, vendor power management, lock state and FCM quotas remain relevant. Report actual verified conditions, not absolute push guarantees.

## P4 — administration and distribution

Document how an administrator creates a Firebase project for the distributed application ID, configures its public client options and separate least-privileged sender credentials in the plugin, configures required outbound access, enables server push where necessary, tests delivery and rotates/revokes credentials. No credentials needed by MatterLeast maintainers. Describe prebuilt corporate APK fallback, private CA/signature continuity and upgrade strategy.

Later evaluate direct UnifiedPush/Web Push with no Firebase dependency. Treat arbitrary registered endpoints as untrusted destinations: authenticated registration, administrator egress policy, SSRF-safe destination validation and redirect/DNS policy, bounded delivery, encrypted Web Push and key/endpoint rotation; no generic arbitrary-URL forwarder. Self-hosted distributor/server options depend on actual deployment and client compatibility.

Do not introduce a public MatterLeast relay. Do not require this plugin for normal client operation. Store publication (#585) may proceed for an honestly described basic client; do not advertise cold push support until its relevant gates pass.

## Execution order

- [ ] P0a runtime Firebase proof of concept on existing lab.
- [ ] P0b read-only server hook probe and decision record.
- [ ] P1 server plugin and explicit registration/delivery contract.
- [ ] P2 client integration and packaging, with fallback.
- [ ] P3 physical-device and server acceptance.
- [ ] P4 admin/store docs; independent UnifiedPush follow-up.
