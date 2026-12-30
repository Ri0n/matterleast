# Mention and channel-reference autocomplete

Composer `@` completion has two independent server authorities:

- users come from the bounded Mattermost `/users/autocomplete` endpoint, with a
  small channel-member set used only for immediate local suggestions;
- user groups come from the referenceable-group search endpoint
  `/groups?q=...&filter_allow_reference=true`.

Do not treat `/teams/{team_id}/groups` as the autocomplete authority. That
endpoint is useful as a local cache of team-associated groups, but it can omit
referenceable custom groups which the official webapp discovers through the
global group search.

## Composer `@` contract

A thread keeps its parent channel for network searches.
Local candidates are available immediately. After 180 ms without a change to
a non-empty prefix, user and group searches run independently.
Each response is guarded by the same query/generation so an older asynchronous
response cannot repopulate suggestions after the user has typed further or
closed completion.

The candidate provider merges, in order:

1. In threads, the root author, summary participants and resident reply authors.
   Look up profiles by ID before sampling channel members. Inspect at most
   512 reply IDs per projection because identities survive body eviction.
   Remote matches with known participant IDs join this tier too.
2. Local and remote channel users, then outside and global users.
3. Special mentions, cached team groups and server group matches.
   An exact group or broadcast token moves to the front.

For prefixes of at least two characters, a successful scoped response with
fewer than eight distinct usernames across local and server results and no
exact match triggers one unscoped autocomplete request. The first eight
rows fill the desktop popup. The unscoped `users` array does not establish
channel membership. DM/GM already start unscoped, so never repeat that call.
An exact username ranks first within its membership tier.

If there are no matching users after successful autocomplete, allow another
350 ms before looking up a plausible exact username. This uses the same
in-flight deduplication and negative cache as rendered mentions, skipping
the linear profile cache scan. Errors do not initiate broader searches.

Candidates are deduplicated by their inserted mention token.

DM and GM channels have no intrinsic `BackendTeam`. Group lookup therefore
uses the current UI team context for those conversations. User autocomplete
does **not** inherit that fallback: it keeps its existing direct-channel scope
and must not send a fabricated `in_team` + `in_channel` pair for DM/GM.

## Composer `~` contract

Channel references use a separate `InteractiveTextEdit::CompletionRule` with
`~` as the trigger. A bare `~` is answered synchronously from the team's joined
channels, so opening the popup never waits for the network. Once the user types
a non-empty prefix, `Backend::searchTeamPublicChannels()` also searches the
server-side public-channel directory. This allows unjoined public channels to
be referenced without preloading or opening Browse Channels first.

The local and remote lists are deduplicated by canonical channel name. The
inserted token is the URL-safe channel `name`; `display_name` is presentation
only. Purpose text participates in filtering but is not inserted into the
message.

As with group mentions, DM and GM composers use the current UI team context
because direct channels do not carry an intrinsic `BackendTeam`.

## Rendered channel references

Rendered message text recognizes `~channel-name` outside existing anchors and
code ranges. The reference is converted to the normal Mattermost team route
`/<team>/channels/<channel-name>`, so clicks continue through
`AppNavigationService` and inherit ordinary channel navigation semantics:
existing destinations are reused, tab duplicate prevention remains active, and
unknown/non-resident targets retain the existing browser fallback.

The renderer derives the team from the owning `ChatArea`; DM/GM views use the
same current UI team-context fallback as composer completion.

## Rendered user mentions

Rendered `@username` references are linkified directly from message text, without
waiting for profile or group-cache requests. Dots within usernames are valid;
sentence-final punctuation such as a period is not part of the link. The
`mattermost-user` route resolves the exact username against local profiles first,
then by the server API if missing.

Message bodies in Widgets and Quick now use the cached profile's existing
MatterLeast display name (first and last name, with username fallback).
Generated mentions retain their canonical username and link, while their
label can change without changing the message. Explicit links, code and
group/special mentions are excluded. Missing username requests reuse the
account-scoped UserProfileService; concurrent lookups coalesce and failed
lookups have a bounded cooldown. Quick tracks the actual username dependencies
of each projected body and refreshes only matching materialized delegates
after profile resolution. This does not synchronize the server's separate
Teammate Name Display preference.

`MessageContentWidget::setMessage()` replaces the QTextBrowser children on
every content refresh (including emoji, font, palette and inline-attachment
updates). `contentRebuilt()` is the single notification used by `PostWidget`
to reapply mention/channel links and reconnect their click handlers. Do not
connect links only during the initial post construction: they would silently
disappear on the next body rebuild.

## Cache role

`MentionGroupService::ensureTeamGroups()` is a warm local cache for rendering,
linkification and immediate suggestions. A successful dynamic group search is
also folded into that team-scoped cache when a team context exists.

The cache is not allowed to suppress server group discovery. This distinction
is important for custom groups and for installations whose group associations
do not mirror the set of referenceable mentions visible to ordinary users.

## Shared frontend provider

`ComposerAutocomplete` is owned by the concrete composer/channel presentation and binds to the retained Account plus explicit channel/team context. Widgets and Quick use the same candidate projection, group-cache warmup, network search limits, canonical token matching and generic token-range helpers. Session changes fence previous responses and refresh active queries; a recovered-editor switch invalidates its prior query. No user directory cache is introduced by the frontend.

Person autocomplete uses the same Cyrillic spelling variants as conversation
discovery. Each scope completes once for the whole spelling set. Merge all
channel members before out-of-channel matches. Apply the global fallback
decision once to the merged result. The completion label may match through
a Latin spelling, but the inserted token remains the actual login.

The shared QtCore `mentionTeamFor` policy gives the channel team priority.
Only DM/GM conversations may use an explicit context that exists in the
account's Storage. The same scope applies to completion, group link rendering
and opening. A reused desktop chat rebinds its active query and refreshes
resident links on a team change. Late member results from another team or
session cannot open the desktop popup. A teamless collection row without a
conversation context does not infer a team from sidebar order.
