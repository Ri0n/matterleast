# Debug logging

MatterLeast disables Qt debug and info messages by default, on desktop and
Android, including the legacy default category. Warnings, critical and fatal
messages remain enabled. This prevents ordinary diagnostic traffic from
filling stderr, the system journal or Android logcat. Qt's native filtering
suppresses message construction as well as output.

For a broad diagnostic session, restart MatterLeast with either:

```bash
MATTERLEAST_DEBUG=1 ./matterleast
./matterleast --debug-log
```

Both enable debug and info in the default and `mattermost.*` categories;
unrelated Qt/library debug and info categories stay quiet. These switches
affect the new process only (exit the existing desktop instance first).
Use `QT_LOGGING_RULES` for precise overrides, including external categories.
Qt's standard higher-priority environment/configuration rules still apply.

## Monotonic timestamps for all Qt logs

The application's default Qt message pattern prefixes **every Qt log category**
with elapsed process time in **seconds.milliseconds**. This uses Qt's built-in
`%{time process}` placeholder (backed by a monotonic clock); it does not
require a custom message handler, so native console/debugger logging and Qt's
category filtering remain intact. The counter starts during process startup
and never jumps when the system clock is adjusted.

Example:

```text
[     8.041s] mattermost.timeline.thread: THREAD_INIT ...
[     8.047s] mattermost.timeline.thread: THREAD_CACHE_TAIL_HYDRATE ...
[     8.051s] mattermost.timeline.trace: MATERIALIZED_RANGE ...
```

The difference between the last two lines is **4 ms**; the fractional part
provides one-millisecond precision without floating-point time calculations.
The same clock is shared by all threads and Qt categories. It is not a
wall-clock date and cannot be used to correlate with a separate process without
an external reference.

The environment variable `QT_MESSAGE_PATTERN` overrides this default as
usual. For example, to include thread IDs or use a wall-clock timestamp instead:

```bash
QT_MESSAGE_PATTERN='[%{time process}s thread=%{threadid}] %{if-category}%{category}: %{endif}%{message}' ./matterleast
```

Plain `stdout`/`stderr` writes from external/native libraries that bypass Qt's
logging API are unaffected. Backend's legacy full JSON dumps to stdout were
removed; do not reintroduce them or log raw request/response content.
The legacy `LOG_DEBUG` macro no longer adds a separate wall-clock prefix, so
its messages follow the same monotonic clock as `qDebug` and `qCInfo`.



## Running with logging rules

Qt reads category overrides from `QT_LOGGING_RULES`. Launch MatterLeast from a
terminal to capture explicitly selected diagnostics:

```bash
QT_LOGGING_RULES='mattermost.following.debug=true' \
  ./matterleast 2>&1 | tee /tmp/matterleast.log
```

Multiple rules are separated by semicolons:

```bash
QT_LOGGING_RULES='mattermost.timeline.*.debug=true;mattermost.following.debug=true' \
  ./matterleast 2>&1 | tee /tmp/matterleast.log
```

To enable all MatterLeast debug categories temporarily:

```bash
QT_LOGGING_RULES='mattermost.*.debug=true' ./matterleast 2>&1 | tee /tmp/matterleast.log
```

Prefer a narrow category during normal debugging: timeline and Following traces
can be very verbose on active servers.

## Useful categories

| Category | Default | Use |
| --- | --- | --- |
| `mattermost.chat.bubble` | warning | Desktop Bubble requested and resolved font, DPI, device pixel ratio, row width, natural/capped/target/actual width (no message content or account IDs) |
| `mattermost.account.restore` | warning | Account state transitions, profile admission, retirement, credential restoration and skipped connection attempts |
| `mattermost.upload` | warning | Attachment selection, multipart transport, upload progress, HTTP response, returned `file_id`, and handoff to post creation |
| `mattermost.activity.trace` | warning | Tray attention contributors, Activity account scope, skipped destinations and counts (opaque account/channel/thread IDs; no message text) |
| `mattermost.following` | warning | Following/Attention thread queries, pagination, merge statistics, unread state |
| `mattermost.notifications` | warning | Message arrival, admission or suppression reason, pinned/followed policy, local sound and popup delivery (no message text or identifiers) |
| `mattermost.timeline.trace` | warning | Virtualized list requests, visible/materialized ranges, navigation locks and read-cursor triggers |
| `mattermost.timeline.channel` | warning | Channel source paging, boundary reconciliation and logical placement |
| `mattermost.timeline.repository` | warning | Physical coalesced GET start/completion and channel history failures |

Examples:

```bash
# Following / Attention
QT_LOGGING_RULES='mattermost.following.debug=true' ./matterleast

# Channel virtualization and navigation
QT_LOGGING_RULES='mattermost.timeline.trace.debug=true;mattermost.timeline.channel.debug=true' \
  ./matterleast

# Enable upload traces (including the informational transport events)
QT_LOGGING_RULES='mattermost.upload.debug=true;mattermost.upload.info=true' ./matterleast
```

For a blank timeline whose `RANGE_REQUEST` immediately finishes without availability, also enable
`mattermost.timeline.repository.debug=true`. `RANGE_BEGIN` shows the raw source count and mode;
`GET_START` / `GET_FINISHED` identify physical requests by their observation sequence, independently of
logical range waiters. A failed channel history GET emits `CHANNEL_GET_FAILED` at warning level with
the endpoint, Qt network error, HTTP status and JSON-object validity, without headers or response bodies.

## Account/profile restoration

Filter `mattermost.account.restore` to trace profile switches and connection state.
`ACCOUNT_STATE` includes the local account ID and old/new symbolic state;
`PROFILE_RESTORE_SKIP` reports the numeric state (0 Disconnected, 1 Connecting,
2 Connected, 3 Unavailable, 4 AuthenticationRequired, 5 SetupRequired),
manual pause and session flags. `ACCOUNT_EDIT_OFFLINE`, `ACCOUNT_CANCEL_LOGIN`,
`ACCOUNT_RESTORE_FAILED` and `ACCOUNT_AUTH_EXPIRED` distinguish authentication
paths. `PROFILE_SWITCH`, `PROFILE_MEMBERSHIP_EDIT`, `PROFILE_WAIT_RETIREMENT`
and `PROFILE_SUSPENSION_FINISH` trace reconciliation.
No credentials, tokens, login names or server URLs are added by these records.

## Attachment upload trace

By default, upload diagnostics omit raw header values, full URLs and response
bodies. Only safe metadata and debug-level header counts are recorded.

For a **local diagnostic build only**, detailed request/response headers can be
compiled in explicitly:

```bash
cmake -S . -B build -DMATTERLEAST_DEBUG_UPLOAD_HEADERS=ON
QT_LOGGING_RULES='mattermost.upload.info=true' ./build/matterleast
```

This enables `UPLOAD_REQUEST_HEADERS` and `UPLOAD_RESPONSE_HEADERS` entries.
Known credentials (cookies, authorization headers, CSRF tokens and common
API/token headers) are redacted, but custom headers may still contain secrets.
Do not enable this option in distributed builds or attach such logs to public
issues without checking them. `QT_LOGGING_RULES` alone cannot turn these
records on when the build option is OFF.

A successful background upload should have the following high-level sequence:

```text
COMPOSER_ATTACHMENT_ADDED
COMPOSER_UPLOAD_START
UPLOAD_PREPARE
HTTP_UPLOAD_QUEUE
HTTP_UPLOAD_START
HTTP_UPLOAD_PROGRESS
UPLOAD_REPLY ... networkError=0 http=201 error=none
UPLOAD_ACCEPTED ... fileId=...
COMPOSER_UPLOAD_READY ... fileId=...
COMPOSER_SNAPSHOT ... fileId=...
COMPOSER_UPLOADS_READY
POST_SUBMIT ... attachmentIds=(...)
COMPOSER_SEND_FINISH
```

Useful failure boundaries:

- no `HTTP_UPLOAD_START`: request is stuck before the network transport;
- progress starts but no `UPLOAD_REPLY`: transport/server path did not finish;
- `UPLOAD_FAILED`: inspect HTTP status and network error. The body is not logged;
- `UPLOAD_INVALID_REPLY`: the request succeeded but the response did not contain
  a usable `file_infos[].id`;
- `UPLOAD_ACCEPTED` exists but `POST_SUBMIT` has no matching `file_id`: the
  bug is in composer state/handoff rather than the upload API.

When explicitly enabled, upload tracing reports transport metadata such as
byte counts, HTTP status, Qt/TLS versions and whether a session cookie is
present. Normal builds do not print HTTP header values, authentication values,
complete request URLs or upload response bodies. Header counts are
available at the debug level. Opt-in diagnostic builds may additionally print
redacted header values. Release builds leave the upload trace disabled
by default.

## Following / Attention

Enable:

```bash
QT_LOGGING_RULES='mattermost.following.debug=true' ./matterleast
```

Important records include:

- `query start` / `request`: which team/page/mode is queried;
- `response`: HTTP result and Mattermost thread counters;
- `parsed`: how many usable entries survived parsing;
- `state`: local DM/GM/thread unread projection;
- `merged`: final Following history + unread merge.

When investigating read-state problems, capture Following together with the
timeline categories:

```bash
QT_LOGGING_RULES='mattermost.following.debug=true;mattermost.timeline.*.debug=true' \
  ./matterleast 2>&1 | tee /tmp/matterleast-read-state.log
```

This allows a read-state report to be correlated with the exact viewport event
that advanced the read cursor.

## WebSocket events

Most high-frequency handled events should not dump their full JSON packet.
Typing events are deliberately silent. If the client prints:

```text
Unhandled WebSocket event '...'
```

keep the event name in a bug report: it may indicate missing client state
synchronization. WebSocket packet contents are deliberately not logged.

For example, `multiple_channels_viewed` must be handled because Mattermost uses
its `channel_times` map to synchronize channel read state across client
instances.

## Filtering an existing log

Common quick filters:

```bash
grep 'mattermost.upload' /tmp/matterleast.log
grep 'mattermost.following' /tmp/matterleast.log
grep -E 'mattermost\.timeline\.(trace|channel)' /tmp/matterleast.log
grep -E 'Unhandled WebSocket event|WebSocket (error|disconnected|reconnect)' \
  /tmp/matterleast.log
```

When reporting a failure, include the trace from a little before the user action
through the final success/error event. For upload problems, include the complete
`mattermost.upload` sequence for one attachment.

### Mobile channel opening

Enable `mattermost.timeline.*.debug=true` to capture repository `GET_FINISHED elapsedMs`, `CACHE_TAIL_RESULT`, controller `OPEN_CLOSE_PREVIOUS` / `OPEN_SOURCE` / `OPEN_BOUND`, and model `REFRESH` / `FIRST_MEASURED_VISIBLE`. HTTP duration includes delivery to the repository callback; cache duration includes worker queue/read time; the first measured visible row is not an actual GPU frame timestamp. No per-message text is logged by channel ingestion.

For channel and thread motion, `mattermost.timeline.mobile.frames.debug=true`
reports one `SCROLL` summary per movement with GUI animation sample count,
maximum interval in milliseconds, intervals over 20 ms and native flick
direction reversals between steps larger than one logical pixel. These
samples use the window's afterAnimating signal, so they cannot establish
actual screen presentation times. Compare them with `REFRESH` costs.
`rebuilt` counts payload constructions. An unchanged resident window can
skip reconciliation entirely. Offscreen Loader work can occur after
reconciliation and is then outside `reconcileMs`.

`REFRESH` also reports `payloadMs`, `prepareMs` and `reconcileMs` separately. Reconciliation includes synchronous delegate creation triggered by model signals, not deferred layout/rendering.

## Investigating a red tray badge missing from Activity

Exit the existing desktop process and start the diagnostic build with:

```bash
QT_LOGGING_RULES='mattermost.activity.trace.debug=true' ./matterleast 2>&1 | tee activity-trace.log
```

Reproduce the disagreement and clear any sidebar text search. Compare `TRAY_ENTRY`
with `ACTIVITY_ENTRY` for the same account, channel and thread. `ACTIVITY_ACCOUNT`
identifies the current View's scope, `ACTIVITY_SKIPPED` records duplicate or missing
channel exclusions, `TRAY_SKIPPED` records unresolved non-thread destinations, and
`TRAY_ICON` records the actual aggregate passed to icon
painting when it changes. `TRAY_ACCOUNT` also records ordinary channel activity.
A tray entry outside the Activity scope is not necessarily stale. These traces
are observational only and do not change acknowledgement or unread state.
The log includes opaque runtime identifiers: redact consistently before sharing;
never commit a real capture or reuse it as test fixture data.
