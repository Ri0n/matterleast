# A9.5 — BackendPost ownership (#462)

This work starts from the merged A9 runtime/desktop split and is independent of the pending #469 audit fixes. Integrate against the up-to-date integration branch after both gates are verified.

## Current contract and defects

- Canonical bodies are values in BackendChannel::posts with a raw ID index. PostResidencyLease counts consumers by channel/post ID. It prevents normal eviction but cannot prevent destruction of the enclosing channel or Storage reset. A lease keyed only by IDs may also outlive one incarnation and release a later body's lease.
- Collection and pending/outbox snapshots are separately shared-owned. A widget borrows a BackendPost reference while maintaining a shared snapshot pointer and a repository residency lease. Deferred QWidget destruction exposes both body and author lifetime hazards.
- BackendPost::rootPost is initialized to null and the current history/thread paths resolve the relationship through root_id. It conservatively forced a scan of resident replies for each root eviction. Its unused legacy PostQuoteFrame path was separate from the active quoted-reply preview.

## Implementation sequence

1. Remove obsolete raw root pointer and unreachable quote path, including the redundant PostWidget constructor argument. Permit independent root-body eviction; retain logical root identity and known thread topology. Regression in existing BackendThreadSummaryTest (this commit; CI pending).
2. Make canonical bodies independently retainable through a single explicit owning handle shared by history and snapshot consumers. Compare a single allocation per body with an ordered nonowning sequence plus owning ID index, or another equally bounded representation. Preserve in-place mutations, independent snapshot semantics and existing ID/source ordering. Avoid a second canonical map or copying bodies into widgets. Do not use shared ownership for users/channels merely to keep a body alive.
3. Bind residency accounting to the actual body incarnation and eliminate duplicated consumer lease state; last handle release must start idle TTL for the correct body. Account/channel removal must detach indexing and release domain ownership without dangling views. Preserve cache pressure, revalidation and recovery demand. Review memory cost of handle/control block and index changes.
4. Make author association nonowning and invalidation-safe (guarded reference or ID resolution). Audit raw author/root/channel references in widgets, previews, editors, notifications, async callbacks and protocol services. Release/disconnect row-specific observers on logical retirement; late emoji events must not access retired storage. Preserve snapshot display semantics when its origin is gone.
5. Migrate PostWidget, editors, pending and collections, then remove obsolete ownership paths and tests. Cover late signals after deletion, canonical identity, repeated replacement, account/channel retirement, root eviction, outbox transitions and memory pressure in existing fixtures. Run full CI and sanitizer checks where available. Measure performance and memory effects.

The precise canonical container and handle API are not finalized by this initial patch. No change to plugin SDK or core GUI dependencies is intended. Do not mark #462/A9.5 complete until lifetime tests and desktop acceptance pass.

## Implementation progress

Canonical bodies now use one make_shared allocation each, owned by the existing chronological list. The existing ID index remains nonowning. PostResidencyLease retains the actual shared body (also for snapshot bodies), with a weak active-body index for recovery and the control block as the reference count. Release compares control-block identity before touching cache state. The channel rejects eviction while another owner exists. No duplicate owning index or body copy. Stack-backed synchronous test fixtures still borrow their local bodies; the PostWidget consumer API and author invalidation are the next migration steps. CI pending.

PostWidget now uses the same owning lease for canonical and snapshot bodies. The extra snapshot-only member and constructor argument are removed; widget fixtures explicitly allocate owned bodies. The post's author is a nonowning guarded QObject pointer, so a retained body cannot dereference a deleted Storage user. Further audit of child widgets and queued signals remains necessary; CI pending.

Logical row removal now retires model/session observers before DeferredDelete, including collection rows; body ownership is retained until physical destruction. Reaction chips and thread summaries ignore callbacks after retirement. Thread summaries resolve roots and participants by ID through a guarded channel, instead of holding a raw root reference. FollowingNavigation and the reverse history iteration were migrated to the owning container. CI pending.

Residency state and recovery callbacks now carry weak allocation identity, not merely channel/post IDs. A stale lease or in-flight response cannot release, validate, or remove accounting for a new incarnation. Added a headless production Account/Storage/PostRepository regression covering channel destruction, same-ID replacement, two consumers, final release, and eviction. Memory budget remains an accounting estimate, not a process RSS limit; externally held bodies can temporarily survive channel removal.

## Repeatable lifetime audit (#819)

Run **Post lifetime audit** manually or on changes to its own workflow. Native
and ASan/UBSan builds run the same focused Qt tests with leak detection enabled
in the instrumented process. Each executable has a separate timeout and failure
status. The workflow records the tested revision, Qt and compiler in the log.

For a local Linux build run
`QT_QPA_PLATFORM=offscreen MATTERLEAST_PROFILE_POSTS=1 build/tests/post-author-grouping-test repeatedHistoryAndCollectionRelease`.
The normal regression uses two small cycles. The audit repeats 12 cycles with
2,048 canonical bodies including 64 replies, one thread source, one independent
pinned snapshot and a real collection row. Each cycle reuses the same IDs.
POST_MEMORY samples report live tracked objects and process RSS in KiB.
Check expiry before dropping weak observers, then measure released RSS after
dropping them, since make_shared can retain storage until the final weak
observer is gone. Compare warmed native cycles separately from ASan quarantine.

The Ubuntu system QCA plugin loads OpenSSL providers for the lifetime of the
process. The first unsuppressed audit attributed 5,620–5,996 bytes per affected
executable to `OSSL_PROVIDER_try_load`. The audit lists this loader separately
in the LSan suppression summary. Other leaks fail the job. Recoverable UBSan
reports are collected across the run and also fail the job.

During teardown a guarded widget pointer can remain non-null after the derived
widget destructor has run. The composer overlay tracks the preview and content
as widgets, and the sidebar delegate checks its parent's live type before
using view APIs. Exercise both filters during child removal and window teardown.
