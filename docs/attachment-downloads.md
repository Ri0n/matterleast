# Managed attachment downloads

Automatic inline image and external-image preview requests are presentation
work. On desktop, a hidden widget or minimized window retains pending preview
requests until shown/restored; edited or removed message content discards its
pending work. Remote image cards reserve bounded placeholder geometry before
waiting for visibility, including files without server-supplied dimensions.

Desktop inline attachments downsample on the worker to the configured preview
rectangle in device pixels. Layout uses the original preview aspect ratio.
Resizing, switching to a grid, or raising the limit reuses the retained raster
without another transfer. Growth beyond its resolution can look softer until
the card is rebuilt. Explicit viewer and clipboard downloads still decode at
full resolution. Decoder scratch space is separate from retained pixel memory.

Desktop Markdown and quote previews share the attachment decode worker.
Before dispatch, snapshot the viewport and configured limits on the GUI
thread. Shrink again only if necessary at publication. Widening the viewport
does not re-fetch the image. External images still pass the raster checks
before scaling, and only failed attachment decoding can start a thumbnail
fallback for non-empty input.

On Quick, message previews are enabled only while the containing
conversation/collection is visible and the application is active; a parked
channel underneath a thread does not start downloads. The normal bounded
foreground prefetch window is unchanged. In-flight transfers can finish and
populate the cache, but failed previews must not start new thumbnail fallback
requests while hidden. This gating does not change WebSocket/push, account
transport lifetime, explicit file downloads, or media-viewer requests.

Desktop binary Open and non-interactive Download both call the account-owned
AttachmentService::downloadManagedFile. The default is the system Downloads
folder plus Matterleast; explicit paths are preserved. Save as and batch export
remain explicit user-owned destinations. No process-temporary Open store.

For plaintext attachments, desktop compact rows and regular cards use the
same read-only code-block viewer, whether opening a saved file offline or
after download. The mobile preview has the same bounded text classification:
up to 1 MiB of valid UTF-8 without NUL bytes; other files use the existing
external-open path. Viewing does not change the original file or its index.

Desktop file bookmarks use the attachment gallery for supported media and
the same managed download and read-only viewer for eligible text. Markdown
bookmarks remain editable pages. Other files use Save As, which is also
available from the bookmark menu and reuses existing local copies.

The desktop binary card lets its fixed-policy icon label derive its size
from the logical pixmap extent (including device pixel ratio), not the
backing-store pixel count. Only the metadata column stretches; the icon
and text retain their six logical pixel layout gap across native styles.

The application-owned download index releases its SQLite connection in an
application post routine, before Qt SQL is torn down; this also covers test
processes that do not enter app.exec().

The download index is a separate SQLite database under AppDataLocation, not
part of the evictable post or HTTP cache. It records the verified canonical
server/user scope (hashed), remote file ID, name, local path, size, modification
time, optional streaming SHA-256, save time and managed/export ownership.
No server ID is inferred from a filename/size match. Existing local references
are validated against filesystem metadata; missing or externally changed files
are not returned. The persistent scope is established only on verified login;
the index survives restarts and is reusable during subsequent offline periods.
Local pending upload references remain session-only.

Managed transfers reserve their size and name globally across accounts, with
a 5120 MiB configurable default budget. Only indexed managed files count;
explicit exports are not automatically deleted or counted. The application
does not automatically delete any files. At the limit, the user can free
space or Save as. The limit is a managed-download admission budget, not a
filesystem quota on unrelated files. A process-wide QLockFile writer lease
prevents two application instances admitting managed transfers against the
same budget. Readers and explicit exports remain available. Staging paths
are recorded in a separate SQLite journal before transfer starts; after a
crash, the next managed writer reclaims only journaled private directories
under their original canonical roots, never similarly named user folders.
Unavailable or redirected roots are left alone. Normal completion or
cancellation removes the staging directory before forgetting its journal
entry. Concurrent external writers are handled by no-overwrite publication.
The transfer streams to an atomic staging file in the selected directory,
verifies its length and hashes received chunks. Publication refuses an
existing destination. Same-account same-name same-content managed files can
share a path without a hard link. Repeated requests for a file ID join the
account's in-flight transfer; cancelling that transfer cancels all waiters.
A successful download is independent of row lifetime; logout retires the
session and drops its incomplete staging data. A completed file is retained
even if indexing fails (with a visible failure message).
 
Android MediaStore and SAF identities share the provider_downloads table in
the same index, scoped to verified account, file ID and destination. On
Android 10+ (API 29), the default destination is MediaStore.Downloads on
the primary external volume, with RELATIVE_PATH Download/Matterleast/.
A custom SAF grant overrides it; Use default releases that override.
No broad storage permission is added. The settings label uses the same
relative path as the MediaStore insert rather than a separate hardcoded
folder. Android 9 keeps SAF and the existing
private Open fallback when no folder is chosen. MediaStore creates a new
row with IS_PENDING=1, streams and checks the exact length, then publishes
with IS_PENDING=0; errors delete only the newly created row. Android
expires abandoned pending rows. Reads and listing are restricted to owned,
completed rows in the intended folder. MediaStore and SAF resolve names
through their own providers; no existing document is opened for writing. Their URI,
streaming digest and size are never returned as a filesystem path. Provider
reservations share the global budget and reject duplicate in-flight writes
for one identity. Provider documents are counted conservatively at their
recorded sizes. Android settings exposes managed usage and explicit Recheck
storage. The worker visits each indexed destination, including previous
folders with a current read grant and the default collection on a mounted
volume. A revoked grant, provider error, partial listing or inconsistent
count leaves that folder's records intact. A later complete listing after
access returns can retire missing URIs. The writer assigns new records a
timestamp beyond the snapshot so concurrent saves survive reconciliation.
Neither reconciliation nor the quota deletes provider files. Private media
playback files remain separate.
On Android a default Save or explicit external Open writes to the effective
MediaStore or SAF destination and records its URI, exact byte count and
SHA-256. On a later presentation the adapter restores the
document into a private viewer file on a worker, checking the actual
stream size and SHA-256 before reuse. An inaccessible or changed document
falls back to an ordinary local/remote source; it never confers reuse
authority. Explicit Save as is still an export. On Android 9 only, without a selected tree, external Open retains its
platform-private temporary fallback.

If the app stops after saving a file but before recording it in the index,
the file stays at its destination. A later request can download it again.
Recheck only reconciles known URIs and never infers ownership from filenames
or sizes.

Desktop Settings displays indexed usage and a refreshable list with Show in
file manager. Manual deletion through the file manager frees space. The binary card's
context menu offers explicit Save as even when the managed limit is reached.
The index does not delete external files, and its fingerprint check cannot
detect an edit that deliberately preserves both length and modification time.

### Desktop inline video

The attachment card adds its actions through Qite's player toolbar API.
Both fullscreen and windowed playback lend the existing player to the
gallery. Unregister inline actions after the triggering signal completes
and restore them on return. The gallery owns its own controls, and the
original card can be pruned while the player is away.

Copy video link uses the account's original file endpoint without credentials
or query parameters. It does not create a public sharing link. Local-only
files and players without a server URL omit the action.
