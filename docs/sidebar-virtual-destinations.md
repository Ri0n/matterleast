# Virtual sidebar destinations and post collections

This note records the model for user-centric destinations that look like navigation entries but are
not ordinary server sidebar rows, plus the common collection semantics needed by Saved, Recent
Mentions, and message search.

## Fixed local destination block

On desktop the four shortcuts live in a fixed footer below the sidebar tabs.
From left to right they are Personal, Drafts, Saved and Recent Mentions.
The current page determines the account in merged views, falling back to
the selected server. Right-click a shortcut to choose a different account.
Drafts uses that account's DraftCountRole, with no badge at zero. The footer
uses default single-line composer geometry, independent of draft height or
the user's minimum. Text and unread filters never hide the buttons.

Each team retains its logical destination block before every server category.
Desktop hides these direct children but reuses their IDs and activation paths.
Saved searches under Favorites remain visible. The shared model order is:

```text
Personal
Saved
Drafts
Recent Mentions
---------------- server-owned categories begin here ----------------
Favorites
Channels
Direct Messages
…
```

These four rows are **direct `TeamItem` children**, not children of Favorites and not synthetic
`SidebarCategory` objects. `VirtualDestinationBlock::Destinations` is the single source of truth for
membership and order.

This structural distinction is important:

- server category `order` and `channel_ids` payloads never contain virtual destinations;
- category collapse/reorder and channel drag/drop operate only on rows whose `KindRole` is Category or
  Channel respectively;
- a drop on a virtual destination is rejected rather than translated into an invented category ordinal;
- reconciliation preserves one stable row per destination and keeps the block ahead of every server
  category without recreating surviving rows;
- `clearTeamSidebar()` destroys direct virtual rows through the normal ownership-aware cleanup path, so
  a materialized Personal `ChatArea` cannot outlive its team row;
- fixed shortcuts do not keep empty filtered desktop teams visible;
- palette-dependent destination presentation is refreshed directly from the team-level rows.

Any code iterating `TeamItem::children` must inspect `KindRole`. A direct child is no longer necessarily
a server category.

## Personal

The user's self-contact/self-DM is exposed as **Personal** (`Личное`) as the first local destination.

`Personal` is a virtual navigation item, but its destination is a real canonical self-DM channel. It
resolves the logged-in user's direct channel with themselves and opens the ordinary channel/timeline
path. If that direct channel has never existed, activation creates it through Mattermost's normal
`/channels/direct` path first; there is still no fake `BackendChannel`.

Consequences:

- `Personal` has a stable local destination identity independent of a server category row;
- the real self-DM keeps the normal channel ID, post cache namespace, unread/history/thread behavior;
- the virtual row is non-draggable and never participates in sidebar category mutation payloads;
- a real self-DM row is suppressed inside Favorites so the same conversation is not shown twice there;
- if the server later exposes the self-DM as an ordinary DM row elsewhere, activating it redirects to
  `Personal` as the user-facing canonical shortcut;
- the row can use the logged-in user's avatar while keeping the label `Personal`.

`SidebarItem::VirtualDestination` and `SidebarItem::DestinationRole` keep this semantic distinction
explicit instead of pretending the local row is an ordinary server channel row.

## Saved

**Saved** (`Сохранённое`) is fundamentally different. Saved posts can originate from multiple channels
and threads, so it does not pretend to be a `BackendChannel`.

It is the second fixed local destination and opens the shared virtualized `PostCollectionView`. The
producer is the paged `/users/{user_id}/posts/flagged` endpoint. Ordinary message context menus can add
`flagged_post` preferences and Saved rows can remove them again. The sidebar row is a concrete
virtual-destination item with no channel context menu: it deliberately cannot inherit mute, profile, or
category-mutation actions from an unrelated real channel.

The destination is backed by a cross-conversation post collection:

```text
Saved
  +-- post A from channel X
  +-- post B from thread Y / root R
  +-- post C from channel Z
```

Each collection entry keeps semantic origin, not a fabricated conversation coordinate:

```text
postId
channelId
rootId      optional; non-empty means the origin is a thread
```

Opening an entry resolves the real channel/thread and then performs ordinary semantic post-ID
navigation. The collection itself never invents channel page numbers or thread cursor adjacency.

## Recent Mentions

**Recent Mentions** is the fourth fixed local destination, after Personal, Saved, and Drafts. Like Saved,
it is a cross-conversation collection rather than a fake channel. It reuses `PostCollectionView`,
collection paging, origin labels, and canonical `AppNavigationService::openPost()` activation.

The producer intentionally follows Mattermost web-client mention-search semantics instead of deriving a
second client-side mention model:

- start with the logged-in user's configured personal mention keys;
- include the first name only when `notify_props.first_name` is enabled and always include `@username`;
- exclude broadcast keys `@channel`, `@all`, and `@here`;
- quote each remaining key before search, so keys containing dashes or other search syntax stay atomic;
- issue an all-team `posts/search` request with `is_or_search=true` and `include_deleted_channels=true`;
- calculate `time_zone_offset` from the user's configured Mattermost timezone, with system timezone as
  the fallback when the profile timezone is unavailable or invalid;
- preserve the search endpoint's result order and paging authority.

The collection derives the query from the account's cached user via `RecentMentionsPolicy` and calls
`Account::posts().searchRecentMentions()`. Transport and collection-response normalization remain
under `PostRepository`; no separate Backend-owned wrapper is needed.

Mattermost commonly serializes notification booleans in `notify_props` as the strings `"true"` and
`"false"`. `BackendNotifyPreps` therefore accepts both those strings and JSON booleans. Recent Mentions
must use that normalized user state rather than reinterpreting the raw profile JSON independently.

Recent Mentions does **not** inherit Attention semantics. Opening the collection does not mutate unread
state, follow state, or mention counters; selecting a result navigates to the canonical conversation,
where the normal read-tracking rules take over.

## Message search

Focus alone must preserve an empty sidebar cursor. When the focused composer is hidden,
Qt may transfer focus to the tree while the central stack is still switching to Search.
Automatically choosing the first row here would open Personal inside that same switch,
leaving two live pages visible. Clicks and keyboard navigation still select rows normally.

Message search reuses the same collection/navigation model as Saved and Recent Mentions. The difference
is lifetime and producer, not row semantics. A magnifier beside the sidebar menu opens the transient
Search page; queries are sent to Mattermost's search endpoint with the server-side search syntax kept
authoritative. The UI exposes the standard modifiers `from:`, `in:`, `before:`, `after:` and `on:`, plus
reminders for quoted phrases, exclusions, suffix wildcards and hashtags. Search can target the
current/specific team or the server's all-team search endpoint when supported.

```text
Saved / Recent Mentions             Search result collection
fixed virtual destination           ephemeral query result set
          |                                    |
          +------------- common entry ----------+
                        postId
                        channelId
                        optional rootId
                              |
                              v
                  canonical conversation
                              |
                        navigate to post
```

This means collection results should not be inserted into `BackendChannel::posts` as if they formed a
contiguous history window. A collection/search endpoint proves only that those posts belong to the
result and their result ordering; it does not prove adjacency in the source conversation.

The shared collection layer therefore owns:

- ordered collection entries and collection-specific paging;
- lazy body resolution through `PostRepository::loadPost()` where needed;
- origin labels/context preview;
- activation into channel versus thread based on `rootId`;
- semantic `goToPost(postId)` after the real conversation is open.

`Saved` and `Recent Mentions` are represented by fixed virtual navigation destinations. Search results
are normally a transient destination created by a search action, but all reuse the same post-collection
view machinery.

### User-driven paging

A collection exposes at most ten new rows for each paging step. Loading the first search page does not
create an unavailable sentinel and does not let `LongListWidget` prefetch trigger another search. Only
a direct user viewport gesture near the bottom asks the collection for the next ten rows.

Mattermost installations do not all implement search pagination identically. In particular, some search
backends can ignore the requested `page`/`per_page` and return a larger bounded result set. The
repository marks such a response as a complete result snapshot. `PostCollectionView` keeps that raw
snapshot buffered, materializes the first ten posts, and reveals the next ten only as the user scrolls.
No duplicate server request is made for those buffered pages. When the server honors pagination, each
user paging gesture requests the next server page normally.

This separation is intentional:

```text
server response                    collection-visible rows
      |                                      |
      | <= 10, has next page                 +-- first 10
      +-------------------------------------->+-- user scroll -> request next page
      |
      | > requested page size                +-- first 10
      +--> buffered complete snapshot ------>+-- user scroll -> reveal buffered 10
                                             +-- no repeated search request
```

### Interactive search input

Search uses the same `InteractiveTextEdit` foundation as the message composer. The widget itself owns
only generic editor/completion mechanics; each use case installs its own completion rules and providers.
A rule defines a trigger prefix, candidate provider, human-facing display text, canonical insertion text,
and additional filter keys.

For search the initial rules are:

- `in:` — candidates are known channels. Matching is case-insensitive `contains` over the displayed
  channel title and, when human-readable, the canonical channel name/slug. Selecting a normal
  public/private channel replaces the typed value after `in:` with its canonical channel name; DM/group
  rows fall back to the channel ID where needed by server search semantics.
- `from:` — candidates are known users. Matching includes display name, username, nickname, first name,
  and last name; selection inserts the canonical username.

The popup opens as soon as a configured prefix is active. Continuing to type filters the existing
candidate set. Selection replaces the complete value belonging to that prefix up to the next whitespace,
so editing in the middle of an existing token cannot leave stale suffix text behind. A leading exclusion
marker is preserved, therefore `-in:` and `-from:` reuse the same rules.

`CompletionCandidate::displayText` and `insertText` are deliberately separate. The first implementation
keeps the editor/query wire representation plain text because Mattermost search syntax is textual. This
also leaves room for a future rich visual token/atom presentation without changing completion providers
or the canonical value sent to the server.

The composer currently inherits the same editor foundation while preserving its existing Enter,
Shift+Enter, Escape, previous-message edit, and auto-height behavior. Composer-specific completion rules
can be added independently of the search rules.

## Cache interaction

The persistent post cache may make Saved/Recent Mentions/Search rows paint quickly because collection
entries identify individual posts. It still receives no extra timeline authority from those collections.
A cached body can satisfy first paint and normal HTTP validation can refresh it, while channel/thread
sources remain the only owners of conversation placement.

## Favorite searches (#511)

A named search is an account-scoped server preference (stable ID, label, canonical query, optional team scope), not a channel or server category membership. Account-wide searches appear in each team's Favorites; team-scoped searches appear only in that team. The shared tree reconciles non-draggable virtual rows after real channels; no changes to server payloads or unread authority. Search responses are sorted newest-first by creation time with an ID tie-break before buffering. Later pages are inserted at their chronological position using exact logical/row insertions, preserving already materialized identities. Unloaded search-engine pages can still contain newer posts: the public API does not offer a chronological server sort, and the client does not eagerly exhaust search pages. A dedicated My recent messages destination is not needed.

### Server synchronization

Use `matterleast_saved_searches` in the existing User Preferences API, one record per canonical query and team scope. The name is a deterministic 32-character hex key (truncated SHA-256 of the JSON scope/query pair); the value is a compact JSON object with name, terms and teamId. This prevents duplicate concurrent creation; server order decides concurrent renames of the same key. No migration from the previous unreleased local-only format. Store the cache and per-key pending values/tombstones in the account catalog, preserve across restart, clear pending only on acknowledgment of the matching request. The Account consumes UserPreferencesSync snapshot, changed and writeFinished signals, filters by category and overlays outstanding edits; the session-owned synchronizer handles HTTP, WS, mutation ordering and stale snapshot rejection. Reconnect refreshes preferences and retries pending writes. Failed unchanged writes remain queued without a polling loop; retry on the next edit or successful reconnect/snapshot. The synchronizer applies acknowledged writes and refreshes if a conflicting same-key realtime event makes their ordering ambiguous. A single snapshot is shared with Saved Posts and the conversation sidebar; no consumer performs a separate preferences GET. No frontend-specific network path. Server preferences are private to the user by ordinary API permissions, not end-to-end encrypted.

### Find in a thread

The desktop thread finder stays inside the originating thread presentation.
The application model scans the current account and root using the repository's
descending thread cursor. It reads only as many pages as needed to find the next
match and keeps matching IDs for Previous. Search pages do not assign timeline
indices or load their bodies into the resident conversation. Opening a match
uses normal semantic post loading and thread navigation. The query matches
message text case-insensitively. Closing, editing the query or replacing the
session supersedes outstanding search work.
