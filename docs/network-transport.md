# HTTP client profile and transport

MatterLeast intentionally keeps one HTTP client profile for all requests sent
through `HTTPConnector`. This avoids Qt-version drift and keeps ordinary API,
plugin and multipart traffic consistent.

## Reference client

The current compatibility reference is the supported official Mattermost
Desktop v6.3.0 release:

- Mattermost Desktop 6.3.0
- Electron 43.0.0
- Chromium 150.0.7871.46

The profile is centralized in `NetworkRequest`; endpoint code should not grow
its own generic browser/client headers.

## Multipart uploads

Use `NetworkRequest::setFormDataBoundary` before posting a form. It assigns
one random token to the Qt body and the Content-Type parameter. This keeps
the browser-style unquoted form without relying on a parser to handle
quoted Base64 delimiters. Qt still streams the file and calculates its length.

For a rejected single-request upload, `UPLOAD_FAILED` records HTTP/2 use,
response size, JSON object detection and the presence of request ID and
version headers. These are clues for comparing responses across routes.
Neither a nonstandard HTTP status nor missing headers identify the responder.
Never replay a file automatically on that evidence alone.

## Multi-server HTTP identity boundary

`NetworkSessionContext` is the new per-account owner for normalized server
host, session token, returned session cookies and CSRF. Its request factory
and policy methods do not depend on global state. Two contexts can be used
interleaved in one GUI thread without exchanging authentication headers;
authentication headers are only added to the matching scheme, host and port.

`NetworkRequest` has **only explicit** `NetworkSessionContext` constructors.
The process-global `legacySession()` and its static host/token/cookie methods
have been removed. There is no implicit current-account identity for any HTTP
request. The production UI still supports only one active full-featured
Backend; enabling multi-server presentation is a separate subsequent step.

`HTTPConnector` accepts a non-owning `NetworkSessionContext*`. When bound,
it applies the owner's credentials at **enqueue** time, replacing any
caller-supplied `Cookie`, `X-CSRF-Token` or `Authorization` headers.
Returned cookies are admitted only when the response origin matches that
context. An unbound connector is **anonymous**: it applies only the stateless
HTTP client/TLS profile, does not synthesize authentication or CSRF headers,
and does not retain response cookies or access any shared disk cache. Both
connector modes allocate their Qt network manager lazily on first use.

An explicitly bound connector uses a distinct HTTP disk cache directory,
derived from a SHA-256 digest of its configured server base URL and stable
account identity (currently the login name). Raw server URLs, usernames and
tokens never occur in cache directory names. On missing identity or filesystem
failure, caching is disabled rather than falling back to another account's
directory. Reset and network-route restart preserve the bound cache partition.
The formerly shared single-account cache path is not reused by anonymous
connectors.
The configured size limit is currently per account; the future session manager
can divide an overall cache budget among connected accounts.
This isolation does not authorize callers to reuse a wrong URL: independent
sessions must still construct requests against their own context.

`Backend` now owns its own `NetworkSessionContext` for its entire
lifetime, and constructs its `HTTPConnector` bound to that context. Its
authenticated login, retry and logout requests, post-login user preferences,
and websocket URL/token are sourced directly from its instance context.
Two independent `Backend` instances can authenticate to separate local
Mattermost API fixtures at once; regression tests also check that cancelling
one in-flight login does not cancel another.

**Migration boundary:** every API request constructed directly by
`Backend` (including `BackendChannelMembers`, `BackendOwnStatus`,
`BackendChannelTopic`, `BackendPostCreate`, and `BackendTeamDirectory`)
now gets an explicit `Backend::networkSession()` source for its URL and
authorization. Async membership callbacks verify the same Backend session
origin, not the most recent global login. Independent Backend integration
tests assert that ordinary post-login profile fetches hit two different
local Mattermost servers, with their own credentials and independent Storage.

Backend login, retry, cancellation, session reset and HTTP authorization
failures mutate only their own `NetworkSessionContext`. The previous ambient
token/host fallback is no longer representable in `NetworkRequest`.
Integration tests verify concurrent independent Backends and ensure reset or
cancellation of one cannot affect another. Test Backends that intentionally
skip login explicitly initialize their own `networkSession()` host.
No current-account global, connection manager or UI switch is introduced.

Before enabling production multi-session operation, route *all* API request constructors,
response `Set-Cookie` handling, websocket login URLs and login/retry/logout
through their owning session context. Revisit services that construct absolute
URLs, attachment caches, and other global state (reaction usage,
server/plugin configuration, etc.) before allowing a second live Backend. Forbid an
implicit-current-account fallback in these paths. Keep context lifetime longer
than queued requests, and guard async replies by their owning session generation.

## Account-owned service transports

`Backend::httpTransport()` supplies the existing account-owned connector
for routine attachment fetching, post creation and post repository requests.
They share the Backend's connection pool, scheduling queue, error reporting
and account-partitioned HTTP disk cache rather than creating duplicate
`QNetworkAccessManager` objects and competing cache directories.

Services whose request lifecycle or expected 404 responses must remain
independent (e.g. thread follow lookups, draft synchronization, channel
reference resolution, emoji discovery, user profile fetches, sidebar requests,
and plugin bundle discovery) retain separate `HTTPConnector` instances
**bound to their owner's `Backend::networkSession()`**. They cannot send
requests to the last-selected account's URL, and cannot send its credentials.
Those secondary connectors intentionally have no additional disk cache.
For efficiency, account-bound connectors create their Qt network manager
lazily on the first request, and reset/reconnect does not allocate another
manager while the service is idle.

Download-to-file streaming retains a separate Qt network manager to avoid
buffering whole files into memory. Its requests use the owning Backend's
`NetworkSessionContext`; it also installs the same no-replay cookie jar
policy as account-bound API connectors. A streamed response cannot silently
populate an independent Qt cookie jar with credentials that outlive logout
or account changes. This is covered by two sequential streaming downloads
from each of two independently authenticated Backends; the local API fixture
tries to set a cookie on the first stream and verifies it is not sent back.
Caller-owned files and API authentication remain separate concerns.

End-of-session cancellation now uses
`HTTPConnector::resetSessionTransports(&backend.networkSession())` to reset
only connectors bound to that exact context, including isolated service
connectors and the shared Backend transport. One Backend's logout cannot
cancel another server's pending requests. `Backend` also tears down its
QObject child services during its own destructor while the account session
and Storage members still exist, preventing references to dead account
state during service destruction.

No process-global current-account fallback, additional timers or model
resets are introduced. Integration fixtures authenticate two Backends to
two local server origins, verify account-correct attachments and channel
references, and prove that reset of one account cancels only its own HTTP
callbacks (even with multiple service connectors).

## Account-owned navigation, links and UI state

UI navigation no longer interprets Mattermost URLs relative to the last
process-wide login. `AppNavigationService` classifies absolute and relative
links against its owning Backend's `NetworkSessionContext::host()`.
Cold-post resolution reuses `Backend::httpTransport()`, fetching post,
channel and team records in the correct server's Storage without allocating
a short-lived `QNetworkAccessManager` for each link.

`PostPermalinkService` constructs copied `/_redirect/pl/` links from an
explicit Backend, and its canonical-SiteURL lookup uses a service connector
bound to that Backend. This keeps official native forward previews anchored
to the correct server even when the two accounts share post IDs. Channel
web links, KTalk plugin requests, and navigation-session persistence keys
also use the owning Backend's server identity. Session-key hashing preserves
the previous `host + unit separator + user ID` layout, so existing
single-account saved tabs remain readable.

Auto-joining a stored public channel reuses its Backend HTTP transport
instead of creating an ephemeral connector per click; an asynchronous reply
is ignored if the sidebar now belongs to a different Backend.

Legacy profile dialogs constructed without a Backend can still render a
caller-supplied avatar but no longer fetch remote avatars using the global
last-login host: without an account they cannot safely choose a server.
Backend-backed dialogs continue to use the shared UserProfileService for
lazy avatar loading and consistent cache updates.

The opt-in AI MCP server now has exactly one QObject-owned instance per
Backend rather than a process-wide singleton. Its short-lived capability
tokens are matched to that Backend's login user and HTTP origin, and are
revoked upon `Backend::sessionEnding()` even when the same user later logs
in again to the same origin. This prevents an AI window in one account from
reusing another account's local MCP endpoint.

There is no process-global current-account facade in the request or transport
layers. New account-aware services must pass the owning Backend context.

## Per-account local post deletion

`LocalPostDeleteTracker` is owned by `Storage`, never a process-global set.
The primary `HTTPConnector` receives a non-owning pointer to that account's
tracker. A DELETE request marks an origin in the current account; its matching
WebSocket event consumes the same account's marker via `BackendChannel`.
Transport reset, failed DELETE and Storage reset clear only the owning
account's markers. Standalone HTTP connectors without a Storage tracker do
not record local post-deletion origins.

The tracker is an in-memory one-shot identity set, with no timers or
persistence; logout/retry does not mutate any other account. A test uses the
same channel and post ID in two independent Storage instances to verify that
only the originating account removes its local timeline row, while the other
treats the event as a remote deletion.

## Common request profile

Every request sent through `HTTPConnector` receives the common profile even
when its caller supplied a plain `QNetworkRequest`:

- official-desktop-shaped `User-Agent`, platform-specific at the OS token;
- `X-Requested-With: XMLHttpRequest`;
- `Accept: */*` unless the endpoint overrides it (file upload uses
  `application/json`);
- `Accept-Language` from the Qt/system UI language;
- HTTP/2 explicitly allowed on Qt 5 and Qt 6;
- redirects limited to `NoLessSafeRedirectPolicy`;
- TLS 1.2 or later, with TLS 1.3 still negotiated when supported.

Qt 5.15 defaults `Http2AllowedAttribute` to false while Qt 6 defaults it to
true. Never rely on that default: protocol negotiation must be identical across
supported Qt versions.

MatterLeast does not impose its own process-global concurrent-request ceiling
in front of Qt. `QNetworkAccessManager` already applies protocol-specific
backpressure: HTTP/1.1 is queued per host/port, while HTTP/2 multiplexes over
the negotiated connection and honors the peer's stream limits. A second global
cap would unnecessarily serialize unrelated requests and hide available HTTP/2
capacity.

## Session cookies and CSRF

Mattermost Desktop's web application uses browser cookies and deliberately
disables the generic Bearer Authorization header so normal CSRF validation
remains active.

MatterLeast mirrors that model for same-origin requests:

- `Set-Cookie` responses update the backend-scoped session cookie snapshot;
- `MMAUTHTOKEN`, `MMUSERID`, `MMCSRF` and any other returned session
  cookies are carried forward in the `Cookie` header;
- non-GET requests include `X-CSRF-Token` when an `MMCSRF` cookie exists;
- token-only logins that did not pass through `/users/login` retain
  `MMAUTHTOKEN=<token>` as a compatibility fallback;
- authentication cookies and CSRF headers are never copied to another origin.

Do not add `Authorization: Bearer` alongside browser-session cookies merely for
similarity. The official Channels web application explicitly disables that
header for its cookie-authenticated request path.

## Headers deliberately not synthesized

Do not fabricate Chromium-only provenance/fingerprinting headers such as
`Sec-Fetch-*`, `sec-ch-ua*`, `Origin` or `Referer` globally.

Those headers are generated by a browser from a real document/navigation
context, and their consistency is checked against the browser networking/TLS
stack by some intermediaries. A Qt request with hand-written browser provenance
can be less coherent than a native request.

Likewise, QNetworkAccessManager/OpenSSL or Schannel cannot reproduce Chromium's
TLS fingerprint simply by changing HTTP headers. If a deployment requires an
actual Chromium transport fingerprint, that is a different networking backend
decision, not another header in `NetworkRequest`.

## Endpoint-specific headers

Endpoint code may add headers that the official client adds for that operation,
for example `Connection-Id` on file upload. The centralized profile preserves
such explicit values and fills only missing common headers.

## Diagnostics

Use the `mattermost.upload` trace for attachment transport comparison. It
records Qt/SSL versions, negotiated TLS/cipher, whether HTTP/2 was used, and
sanitized request/response headers. Authentication and CSRF values are redacted.

## Offline startup and saved-session recovery

The login dialog never considers a persisted token sufficient proof of
authentication. `/users/me` must return a successful HTTP response containing
a nonempty user ID before `Backend::loginSuccess()` mutates Storage, starts
WebSocket or allows the main window to be constructed.

Saved-token auto-login retries transient DNS/transport failures and temporary
HTTP 408/429/5xx responses every three seconds while keeping the login dialog
open. Invalid/expired credentials (401/403 and other permanent client errors)
stop automatic attempts and return control to manual login. A manual login
cancels any pending automatic retry. This prevents partial main-window
initialization that cannot recover by merely establishing WebSocket later.

## Reply lifetime during HTTP transport restart

When reconnecting after a network route change, the HTTP transport replaces
its network manager. The outstanding GET requests are replayed on the new
transport, while mutations are not replayed automatically because they may
already have been applied by the server.

Calling `QNetworkReply::abort()` can invoke callbacks synchronously.
Those callbacks can enter nested event loops or destroy other outstanding
replies. Therefore restart iterates `QPointer`-guarded replies, checks that
each reply is still active before aborting it, and tracks destruction to
prevent stale pointers and incorrect active-request accounting.

### Sign-in diagnostics

Capture login failure summary and bounded diagnostic details before the Account retires the pending Backend. Widgets and Quick consume the same classification; HTTP response codes do not by themselves change saved-token retry policy. TLS verification errors are recorded without bypassing certificate verification. Diagnostic text includes Qt error identifiers and recognized API error fields, never request/response dumps or authentication headers; supplied credentials are redacted. Durable unverified account configuration is a separate follow-up.

## Bundled trust anchors for private deployments

By default, all Matterleast builds embed `certificates/matterleast-ruca-bundle.pem`
(the Russian Trusted Root CA and two Russian Trusted Sub CA certificates).
These certificates extend the Qt application trust store for any hostname, not
only Russian domains. They do not modify the operating system trust store.
Set `MATTERLEAST_BUNDLE_RU_CA=OFF` to omit this bundle.

To add other public CAs, set the CMake cache string `MATTERLEAST_EXTRA_CA_CERTIFICATES` to a semicolon-separated
list of public certificate files (PEM, including bundles, or DER). Paths are
absolute or relative to the source root. The build stages numbered copies into
Qt resources; configure fails on missing or empty inputs and changes to those
files trigger reconfiguration. No files are required on the deployed device.
Never include private keys.

The shared runtime installs these anchors before starting plugins or accounts;
the Android cold-call verifier does so separately in its own Qt process.
Existing default and enumerated system CAs are preserved and duplicates removed
from the additions. Explicit CA configuration disables Qt's lazy root loading,
so builds with bundled certificates take a snapshot of Qt's enumerated system CA list at startup.
Malformed resources are logged and the default trust configuration remains
unchanged (no partial installation). Disabling the bundled CA and leaving the extra CA list empty leaves Qt's
normal trust behavior untouched. Hostname, expiry and certificate-chain verification
are not bypassed. Added anchors are trusted process-wide, not just for one
account or domain.

This covers Qt Network (including HTTPS and WSS). Android's local WebRTC WebView
uses bundled assets and DTLS fingerprint verification; its trust settings are
unchanged. TURN over TLS, external browsers, and other independent TLS stacks
are outside this option's scope.

## WebSocket health after suspend

A desktop sampling gap of at least one heartbeat reply timeout triggers the
same account-level connectivity hint as a network change. This reuses the
existing one-second timer and includes accounts already waiting for retry.
An idle user with a running event loop does not trigger the hint.

The connector checks wall time before sending a ping or accepting its reply.
The deadline is 10 seconds for an outstanding ping, or one full interval
plus the reply timeout (30 + 10 seconds) from the previous answered ping's
send time. Repeated hints cannot extend it. A stalled event loop or a large
forward clock adjustment can also expire the transport.

Expiry aborts only the socket, retaining the stream ID and sequence. Normal
reconnect verifies replay or recovers the catalog, restores the session's
HTTP transports and refreshes presence through UserProfileService. No
separate status query runs on wake or on a successful ping.

## WebSocket reconnect pacing

Backend owns the per-account retry timer (1.5, 4, 15, 30, 60 and then
120 seconds). A platform connectivity hint or foreground resume may accelerate
one retry. Further hints inside the current backoff interval cannot repeatedly
restart HTTP transports or cancel that timer; only a verified WebSocket
connection or session teardown resets the retry history. A connectivity hint
is not proof that a particular server is reachable. The shared AccountManager
subscribes to Qt network changes; the Quick frontend must not subscribe again.
Logs distinguish scheduled retries, expired timers and accelerated retries.
