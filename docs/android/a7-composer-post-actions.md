# A7 — composer and post actions
Status: started; immutable submission and draft/service binding accepted (#447). [Roadmap](../android-architecture-plan.md).

## Thread mentions

Quick previously supplied only the channel and team. Pass the conversation
root at construction. Ranking stays in ComposerAutocomplete alongside the
Widgets path, without changing session guards or network scope. See
[mention ordering](../mention-autocomplete.md). The shared regression test
covers thread and channel contexts. Device behavior remains unverified.

## Existing and findings
OutgoingPostCreator inherits MessageTextEditWidget; cpp ~2239 lines at baseline, legacy LGPL header credits Lyubomir Filipov. Mixed methods include startSendPostSequence/prepareAndSendPost/sendPost/finishSend/failSend, startAttachmentUpload/releaseComposerAttachmentUploads, draft save/restore/flush/discard, edit/cancel, priority/poll, emoji popup, voice gesture, file dialog/drag, QTextCursor. Existing DraftService/DraftStore, PendingPostService, PostCreateService, AttachmentUploadService, PostRepository, QuotedReplyFormat/Controller, VoiceRecordingPolicy, MentionAutocomplete, ReactionUsageTracker. See [composer markdown](../composer-markdown.md), [quoted replies](../quoted-replies.md), [mention autocomplete](../mention-autocomplete.md), [post context](../post-context-menu.md), [presentation chain](../post-sources/presentation-chain.md).

## Target / preserve
Prefer the existing Account-owned DraftService and PendingPostService, and Backend-owned PostCreateService and AttachmentUploadService, for semantic draft/edit/reply/quote submission and upload state. A shared editor state object is justified only by independent lifetime or actual reuse, not as an umbrella controller. Service owns in-flight upload/send and pending entries; UI destruction cannot cancel committed send unintentionally. Draft ownership and send snapshots must be explicit (switch/edit while async). OutgoingPostCreator is desktop frontend only, future MessageComposer.qml and terminal editor independent. Text buffer selection ranges (UTF-16 if needed), IME, formatting visual, clipboard/file/drag/picker handling stay frontend; shared semantic formatting helpers only where justified. Multimedia recording adapter outside core. Reuse existing services, no new outbox/cache, preserve retry, upload limit, quote/forward modes, canonical SiteURL, emoji scope. Shared post actions reuse permissions and services for edit/delete/reaction/forward/poll/follow/save/mark unread, frontend handles confirmation and rendering, no bypass validation. Split semantic structured content from QTextDocument and color/font renderer, do not rewrite Markdown parser.
## PR sequence and checks
A7.1 inventory method/ownership/lifetimes and draft/send fixtures; A7.2 extract state and draft/edit/quote; A7.3 attachment/upload/send state and errors; A7.4 semantic actions and metadata; A7.5 optional recorder/emoji/mention adapters and widget cleanup. Use existing DraftStoreTest, OutboxPostSourceTest, ForwardPostDialogTest, QuotedReplyFormatTest, VoiceRecordingPolicyTest, MentionAutocompleteTest, MessageTextEditWidgetTest, ComposerPreviewMarkdownTest. Add tests switching account/chat during send/upload, UI destruction, retry, late confirmation, edit conflict, draft restore, Unicode/IME boundary and permission failures. Desktop controls/look unchanged. Source extraction licensing must follow separate plan; no automatic MIT on derived old composer code. Pending.

### Quick keyboard composition and submission

A predictive keyboard can display the last word in `preeditText` while `TextArea.text` and the saved draft still contain only the prefix. The send button keeps editor focus. Quick asks the input method to commit before ordinary sends, edits and opening the scheduling dialog. It checks the destination again after commit and blocks incomplete submissions. Preedit alone keeps the voice gesture inactive. The existing text-change path updates classic emoji ranges and the draft. DraftService and the outbox need no changes.

The host Quick smoke injects preedit and commit events separately. CI pending. Physical Android checks still needed for rapid send, edit and a one-word message with predictions enabled.

### First extraction

Ordinary message submission now accepts editor text, quoted post identity and immutable top-level metadata in PendingPostService::enqueueMessage. It constructs the wire quote once and stores the metadata alongside the existing pending identity; PostCreateService receives that metadata explicitly on each attempt. The old session-local metadata map, expiration timer and composer postAdded hook are removed. Editing a quoted message preserves its fallback through PostCreateService. The desktop editor holds a guarded reference to the existing DraftService instead of resolving draft operations through a transient Backend.

PostCreateService and AttachmentUploadService are lazy QObject children of Backend, accessed directly; their previous static Backend-keyed maps are removed. Upload staging validates Storage identity, clears on full session reset and uses a service-wide generation to reject stale completions after release/restage. They do not outlive the network session. Outbox records retain completed file IDs and metadata when the account suspends; explicit retry uses the same pending ID, quote and metadata with the replacement session. Process restart still recovers text/reply/attachment paths as a draft rather than automatically resending; recovery of priority into a draft is not part of this change. Remaining edit/poll/upload coordination, semantic mention actions and actual widget lifetime still need work.

Tests extend the outbox fixture for immutable quote/metadata and the multi-server integration fixture to inspect identical REST payloads on two explicit attempts after session replacement. No new frontend controller or cache.

The desktop composer now retains guarded references to the existing repository and outbox alongside DraftService. Editing obtains its residency lease from the repository; ordinary submission does not instantiate PostCreateService solely to enqueue an outbox message. Session-only edits, polls and upload retries still require the Backend; editor lifetime itself has not been detached from that session.

The ranked emoji strip now reads the retained registry and canonical channel's server endpoint rather than accessing the transport for display data. Full catalog browsing still uses the session's EmojiPickerWidget. Submission checks session availability before building a retry or outgoing snapshot and derives the pending identifier from the channel's retained login user. This is a guard for missing transport, not an offline-send policy change: enqueue still requires a session, and composer and attachment lifetimes remain subject to the desktop retirement barrier.

The desktop composer is initialized with Account and binds the retained draft, outbox, post repository and emoji registry once. Session changes only rebind upload observation and destroy the transport-bound full emoji picker. An interrupted edit/poll retains its retry snapshot; old-session completions cannot mutate the editor. Unsent local attachments are re-staged on replacement, and Send remains disabled without a session. Offline enqueue policy is unchanged.

### Composer operation ownership

The editor now snapshots one ordered list of PendingAttachment values rather than parallel vectors. AttachmentUploadService resolves edit batches using the same staged uploads, reusing ready IDs and retrying failed entries; no direct uploadFile calls from the editor. The observer is receiver/session scoped, not an extra upload owner. PostCreateService owns poll command parsing, correlation and timeout (60 seconds), with one pending submission per channel/root. A successful command response is not acknowledgement; the matching realtime bot post completes the operation. Matterpoll lacks an operation token: another client's identical poll in the same destination is intrinsically ambiguous. NewPollDialog takes explicit initial context and has no composer lookup or side effects on getData(). Edits freeze the quote fallback before submission, rely on their REST result rather than arbitrary channel edits, and release staged uploads after success. PendingPostService generates the existing user:millisecond token with monotonic local allocation. No new ComposerController. Existing integration fixture now exercises upload reuse and poll correlation without a composer. Manual desktop behavior and CI pending. Generated clipboard files now use a durable application-local directory, not a composer-owned QTemporaryDir. The outbox preserves generated files across editor destruction, retry and restart recovery; successful durable removal cleans only recognized generated UUID paths, excluding paths still referenced by other pending/recovered drafts. Unsuccessful persistence retains files rather than risking data loss. Explicit editor attachment removal and successful edit release generated files. Remaining work includes shared structured post actions, editor-independent draft coordination, attachment persistence for ordinary unsent drafts and eventual cleanup of orphaned generated files after crash/failed persistence.

### Ordinary attachment drafts

DraftService and the existing DraftStore format now preserve ordered local paths in both ordinary and recovered drafts, including attachment-only drafts. A draft with local attachment intent is local-only until its attachments are removed or the message is submitted; remote snapshots and deletion events cannot overwrite it. Existing remote-copy tracking is retained so a subsequent discard can delete an older server draft. Restored inline image markers are rebound to newly staged upload IDs by ordinal; removal/reindexing is installed for every attachment list, not only after Insert Image. Startup outbox recovery deduplicates against an ordinary draft only if its text, quote and ordered paths match. Generated file unlinking is no longer performed on the editor's pre-removal signal (durable draft may still refer to it); eventual orphan cleanup remains separate. Existing draft-store and multi-server tests cover attachment-only serialization and retention across actual session replacement. No schema bump. CI pending.

### Shared forwarding operation

PostCreateService captures the immutable source/context snapshot and owns the complete forward transaction (privacy checks, canonical permalink resolution, optional DM creation, final target revalidation and REST acknowledgement). ForwardPostDialog retains destination/search presentation and navigation after success only. Both forwarding variants and private-channel rejection use the same production operation. Existing wire-payload dialog tests exercise the shared path; a service-only negative test rejects private cross-conversation or new-DM forwarding before any request. CI pending.

### Shared post actions

Backend's existing protocol facade now exposes setPostSaved, setPostPinned and reactToPost; the hover toolbar, reaction chips, picker and collection rows no longer construct flagged_post preferences or duplicate reaction/pin dispatch. Picker selection is idempotent while chip clicks toggle; server-backed pin state changes only on successful HTTP acknowledgement. Existing create/edit/poll Backend entry points delegate to PostCreateService rather than keeping separate REST implementations (including the obsolete Matterpoll dialog endpoint). No new service or controller. Existing loopback integration test covers wire identity, save state, duplicate reaction suppression and rejected pin. CI pending. Delete selection and read/follow already use shared transport/FollowingModel; no change to selection semantics.

### Managed attachment cleanup

Once per desktop startup, under the existing single-instance lock and before account recovery, inspect every on-disk draft/outbox metadata record, not just active accounts. Only recognized generated UUID filenames older than seven days are pruned; recent, unknown, symlinked or referenced paths are retained. Unreadable, malformed or unknown-version stores block cleanup entirely. The same durable-reference check protects terminal generated-file deletion across accounts. No encrypted message contents are decrypted. A temporary-directory fixture covers other-account draft and outbox references, stale orphan, recent file, arbitrary filename and malformed store. This is deliberately conservative: an orphan from a failed save may remain until a later startup. CI pending.

### Durable picker imports

Mobile copies selected files (including Android content-provider paths through QFile) in a cancellable worker into application-local `imported-attachments/<uuid>/<filename>` storage. The filename is one sanitized component and UUID directory isolates duplicate names. QSaveFile publishes a complete copy only; the worker never touches Account, Backend or editor objects. Completion is fenced by composer identity and merges into the latest draft; navigation/recovered-editor switching invalidates stale work. Shared managed-file cleanup and startup reference-aware pruning recognize imports, so an outbox/draft reference keeps them across restart. The host outbox fixture covers import bytes/name, cancellation, handoff cleanup and referenced/unreferenced pruning. Device provider behavior still needs acceptance.

### Native reminders and scheduled messages (#558, #559)

- Post actions share the authenticated PostCreateService reminder request (Unix seconds); the server owns delivery and confirmation.
- Scheduled submission uses the same attachment preparation and composer snapshot as immediate submission, but never enters the ordinary pending-post outbox. The server owns delivery (Unix milliseconds). Clear only the acknowledged, unchanged draft; preserve it on failure or ambiguous response.
- The authenticated client config and license determine scheduling availability independently for each account. Unsupported servers retain ordinary send and reminder behavior.
- Widgets expose scheduling through the existing Send button context menu. Quick keeps all formatting, preview, priority and scheduling actions in one horizontal Flickable with a fixed 40-unit height and an always-visible trailing menu. Both presentations use the same command list, capability/enablement checks and dispatch; unsupported scheduling and thread priority remain hidden. The Quick smoke test checks geometry and overflow at 240, 320 and 400 units; physical touch/IME acceptance is pending.
- Drafts exposes a server-backed Scheduled dialog for reviewing, rescheduling, editing text, and cancellation. Existing scheduled file IDs, thread and priority properties are preserved. Refresh on scheduled-post events and realtime recovery. No recurring schedule creation or send-now emulation.
- Validation: loopback REST and time-preset tests added; CI and a licensed Mattermost server / physical Android acceptance remain to be verified.

### Priority labels and scheduled conversation indicator

- Read `metadata.priority.priority` in BackendPost, preserve it on resident snapshot refresh, and include the same metadata in pending-post snapshots. The disk cache already stores raw server JSON. Quick timeline and collections share the same post projection; Widgets and Quick render Important/Urgent for incoming and outgoing posts, hide labels on deleted posts and keep ordinary posts unmarked. Widgets does not collapse a priority post into an author-run continuation.
- PostCreateService owns a session-local count snapshot derived from the existing server scheduled-list endpoint. Channel count includes threads; an open thread uses its exact root ID. A first visible conversation requests the summary, subsequent conversations reuse it; schedule events, capability changes and realtime recovery invalidate it, with one summary request in flight and generation fencing. No local send inference or polling. The indicator opens the existing scheduled management UI filtered to that conversation (Quick navigates via Drafts); failed items in the server list are included and remain manageable. Partial retrieval failures do not publish a partial count. The snapshot is not persisted and is hidden on unsupported/disconnected sessions.
- Widgets uses the persistent scheduled-message count as confirmation: a single 450 ms opacity pulse on an authoritative count increase, without a separate toast, layout change or optimistic count. The indicator is hidden at zero. Visual acceptance remains pending.
- Validation: existing backend loopback fixture covers summary reuse, channel/thread scope, invalidation and priority parsing/refresh; Quick smoke covers incoming/outgoing priority visibility. CI and physical device acceptance pending.

### Scheduled-message UX revision (maintainer feedback)

- Desktop: scheduled rows use the same virtualized PostListWidget/PostWidget presentation as other collections; separate local-date headers, clickable send time and per-row delete, retain the edited ID across reordering. Scheduled entities remain server entities, never authoritative timeline posts or outbox entries. Render read-only snapshots with scheduling timestamp and preserve the original wire fields for mutation.
- Mobile: the scheduled list occupies the collection screen rather than a popup; render MessageBubble, local date headers, rescheduling via timestamp and per-row deletion.
- Target composer editing: exact account/channel/root/ID, isolated from ordinary drafts, original attachment IDs/props/priority retained, save text in place or reschedule; cancel restores the ordinary draft rather than destroying it. Send Now is not atomic in upstream: webapp creates a post then deletes the scheduled entity; require explicit acknowledgement and avoid blind retries/duplicate delivery on uncertain outcomes. Do not fake a native endpoint.
- Implemented in #560: scheduled-only post presentation projection shared across Widgets and Quick; desktop double-click opens the real composer, Android tap opens it from the separate collection screen. Time-only rescheduling reads the current collection snapshot, retains the ID and recenters the reordered list. Existing ordinary drafts remain separate, including when cancelling a scheduled edit.
- Send Now uses acknowledged ordinary creation followed by schedule deletion, with a session-local duplicate-attempt guard; it warns if delivery is uncertain or deletion fails. There is no server atomicity, including across devices or reconnects. Existing attachment IDs are preserved; adding/replacing attachments and recurring-message immediate delivery are not supported by the scheduled editor.
- Extended the loopback test for read-only projection, PUT field preservation, and DELETE. Build/test CI and visual acceptance on desktop and physical Android still pending.

### Read receipt presentation (#562)

The normal interactive timeline renders a server-accepted check for authoritative own user posts, independent of optional server plugins. Pending and failed rows retain outbox state. Desktop and Android consume the same session-scoped protocol state; scheduled, deleted and system posts are excluded. The DM provider stores a conversation watermark, not a receipt for each message; it deliberately does not apply that watermark to collapsed replies. The mention provider renders two checks as soon as at least one eligible mentioned recipient confirms a post, with reader names in the tooltip (not an all-members-read claim). No receipt state is written into the ordinary history cache or outbox.

Bubble receipt markers use the lower trailing corner with equal bottom/right insets; a single check is right-aligned within the stable two-check slot. Desktop reserves a trailing gutter to prevent overlap without adding a line, while Modern preserves its author/continuation placement. Both frontends use compact ! / !! priority markers in the header, with translated descriptions in tooltips. No changes to model or transport ownership. Geometry and marker smoke checks updated; device appearance and CI remain to be verified.

See [read tracking](../following-attention-read-tracking.md#optional-server-read-receipt-providers) for transport, scope and limitations. Added loopback integration coverage; CI, real plugin interoperability and physical Android verification are pending.

### Final post-length validation

The server's MaxPostSize is retained in account Storage and shared by the existing config consumers, composer admission and PostCreateService. Count Unicode code points on the final wire Markdown after quote and local attachment reference expansion; check ordinary creation (including forwarding and Send Now), PATCH, schedule creation and scheduled update before the post mutation. A local creation rejection is definitive and non-retryable; Send Now releases its duplicate-attempt guard on local failure without deleting the schedule. Existing editors retain their input. No new config request or frontend-specific transport. Attachment byte limits and native IME acceptance remain separate. Existing Unicode and native scheduling loopback tests extended; CI pending.

Quick inline custom emoji now use the active Account's retained EmojiRegistry in the shared Markdown formatter. A formatter-only image property authorizes registry-generated images; all ordinary Markdown images still become validated attachment delegates or alt text. The existing emoji revision notification refreshes visible bubbles and draft preview after lazy resolution. Inline/Jumbo dimensions and local smooth raster paths reuse EmojiPresentation/EmojiRaster; no separate registry or network fetch. Quick smoke covers cold resolution, account isolation, code and raw image URL exclusion, and mixed attachment projection. CI and Android device acceptance pending.

Partial text quotes use the shared QuotedReplyFormat helpers, with no new draft metadata or controller ownership. Quick offers a read-only text selection surface from the existing post action popup (not a change to whole-post long-press selection); the quote action revalidates the exact post and conversation, and the composer checks its own destination before inserting at the cursor. The common permalink projection excludes quote-only references. Physical touch selection and IME focus require device acceptance; shared formatter and forwarding regressions cover the wire text and preview policy.

### Inline reply destination

The desktop editor owns the temporary inline target. QuotedReplyController
selects it on explicit Reply in inline mode, then sets the structured quote.
The single-line starter preview appears above the quote and truncates overflow
with three dots. Its muted label underlines on hover. The label and colored
icon form one link. “Starting a thread” reveals the starter in the channel.
“Replying in thread” opens the existing thread without toggling it closed.
The label follows reply summary changes while composing. Both previews can
be cancelled independently.
The attachment action moves to the right while either context is active.

The channel editor keeps its DraftService binding. Its temporary thread target
is copied at submission and applied only to outbox delivery, independently of
quoted-post metadata. Successful admission consumes the channel draft and
clears the preview. Cancellation preserves editor contents. Editing and
scheduling require cancelling the inline target first. OutboxPostSourceTest
passed with an existing thread draft and a separate inline submission.

The Qt 6 offscreen composer regression passed for stacked previews, independent
cancellation, attachment positioning, multiline input and live palette changes.

The desktop editor rejects incompatible edits and scheduling before changing its draft.
Selecting an inline target is allowed with unsent text or attachments and blocked during
editing or submission. Inline excerpts retain up to 256 UTF-16 units and cache their
elided label until the text, font or available width changes.
ConversationActionsMenuTest and ThreadTabsIntegrationTest passed on desktop Qt 6,
including draft preservation and explicit versus automatic thread destinations.

The full picker previously used Quick text for Unicode while ranked reactions opted into fixed-size rasters. On one Android 17 device only the grid appeared displaced. EmojiGlyph now uses the existing reaction image provider whenever a raster URL is supplied. Custom images retain priority and unavailable images retain the text fallback. Grid geometry, account scope and selected wire names are unchanged. The Quick smoke test checks the first smiley delegate and its dimensions. CI and device verification pending.

The picker previously fit 7 × 5 full cells at 320 logical pixels. The grid now divides the width into columns of at least 38 logical pixels and requests seven complete rows. The reaction popup can use up to 440 logical pixels. Unicode artwork has built-in margins, so both reaction surfaces use a larger extent for Unicode than for custom images. The existing Quick smoke checks 8 × 7 cells at width 320. CI and physical device checks pending.
