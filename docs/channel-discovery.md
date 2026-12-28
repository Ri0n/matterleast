# Channel and conversation discovery

This document owns the UI contract for finding/creating team channels and direct/group conversations. It is intentionally separate from sidebar ordering/reconciliation: discovery dialogs may materialize or open channels, but they do not own server sidebar category state.

## Entry points

The visible sidebar category headers are the primary discovery affordances:

- **Channels +** opens `TeamChannelsListDialog` for that category's team.
- **Direct Messages +** opens `UserSearchDialog` in `ConversationPicker` mode.
- The Channels toolbar **+** menu offers **Direct or group messages…**, **Browse public channels…**, and **Add another team…**, independently of the scroll position of the tree.

Desktop category headers and the shared conversations header are disclosure controls. They never take focus or selection. Up and Down highlight expandable headers with the hover color, and Enter toggles the highlighted header. Collapsing a category can hide the selected channel while its conversation stays open. Reopening restores the visible selection. Vim Follow and Follow in new tab both toggle visible expandable category headers after assigning hints to conversations. Category drag operations use the pressed header independently of the active row. The delegate handles the add and menu hit areas before toggling expansion.

## Cyrillic person queries

The shared person filter checks the literal input and bounded Latin spellings
for Russian text. Local matches work from the first letter. For at least
three Russian letters, users/search sends at most four distinct terms in
total, including the original, per scope. Each request keeps the same team,
membership constraints and limit. Merge successful replies by ID in query
order, applying the original limit to the combined list. Nothing rewrites
stored profiles, outgoing usernames, or message search. No AD setup is needed.

## Public-channel browser

`TeamChannelsListDialog` uses `LongListWidget` as a view of the session/team-scoped `PublicChannelDirectory`. The directory owns sparse range demand, coalesced HTTP pagination, member counts, debounced search, result replacement and retirement. An error is not evidence of the directory end. A late full page cannot reopen a known end. HTTP pagination is an input to the directory source, not a reason to use a table widget.

Rows follow the same visual identity as the sidebar:

- use `ChannelIcons::channel()` for public channels;
- show the channel display name as the primary line;
- show joined/member-count/purpose metadata as a subdued second line;
- do not render the channel header in the list.

Member counts are loaded in batches through `POST /channels/stats/member_count`. The ordinary team public-channel endpoint does not return a total count, so the directory may display a lower bound (for example `100+ channels`) until a short final page proves the end.

The dialog also owns **Create channel…**. `CreateChannelDialog` collects display name, URL name, purpose and public/private type; `Backend::createChannel()` materializes the returned team channel and normal navigation opens it. Both frontends refresh the affected account/team's server-owned category snapshot on the confirmed membership signal; the category-change notification reconciles the sidebar. Do not add speculative category membership in the creation UI.

## Conversation picker

`UserSearchDialog::Mode::ConversationPicker` is the shared DM/GM workflow. Generic user-selection uses of `UserSearchDialog` must remain unaffected.

The picker has two independent inputs:

1. the ordinary text filter/search field;
2. a **Participants:** chip row.

Filtering composes differently for DMs and GMs:

- non-empty text -> DMs use ordinary text search, independent of participant chips;
- non-empty text + selected participants -> GMs must both contain all selected participants and match the text;
- empty text + selected participants -> show existing DM/GM conversations containing all selected participants;
- both empty -> show the existing DM/GM switcher exactly as the default view.

Double-clicking a person adds that user to Participants. Double-clicking a GM resolves its small authoritative member set and adds all remote participants. Chips are removable with their × button.

A matching GM is an **exact** match only when its remote participant set equals the selected participant set. Superset matches are discovery results, not substitutes for the requested conversation.

Action rules:

- exact selected existing conversation -> **Open chat** only;
- partial/superset match, or no participant-filter result -> **New conversation**;
- without participant chips, selecting an existing DM/GM offers **Open chat**, while selecting a new person offers **New conversation**.

One selected remote participant creates/opens a DM. Two or more use `POST /channels/group`; Mattermost itself canonicalizes the participant set and returns an existing GM when one already exists.

## Desktop posting permissions

On showing a team channel or thread, the composer resolves the current user's effective roles
using the same backend lookup as member management. It checks `create_post` and, for public
channels, also accepts `create_post_public` from team or system roles. A complete negative
result hides the entire composer panel without discarding the draft. Editing is a separate operation.
Incomplete role data leaves posting to the server. Direct and group messages skip the lookup.
Checks are repeated on session change and on showing the editor again after a minute.
The server remains authoritative for changes and additional access policies.

## Adding channel members

The channel-member list shows names and custom status (emoji and text) on the first line, presence on the avatar, and role and direct removal actions on the second line. Clicking the avatar opens the profile without changing selection.
Custom-status profile updates refresh existing rows; expired statuses are suppressed when rendered. Do not display other users' `last_viewed_at`:
Mattermost sanitizes this private field, and its placeholder is not a meaningful viewing date.

`ViewChannelMembersListDialog` exposes **Add members…** for active public/private team channels when
`Backend::canAddChannelMembers()` resolves the corresponding `manage_public_channel_members` or
`manage_private_channel_members` permission. It reads the current user's effective channel/team
membership roles and system roles, then resolves permissions through `/roles/names`. Do not infer
permission from ownership, `scheme_admin`, or hard-coded built-in role names; custom permission schemes
can grant or remove this action. Failed role lookups leave the action hidden. The POST endpoint remains
authoritative if permissions change while the dialog is open.

`UserSearchDialog::Mode::ChannelMembers` reuses the conversation picker's participant chips and
multi-person selection. It merges bounded team-user searches with `not_in_channel_id` and
`in_channel_id`, so existing members outside the paged member-list cache are also classified.
The secondary row text distinguishes **Already in channel** (not selectable) from
**Not in channel**. Successful additions retain their result rows with the updated membership status.
Local DM/GM discovery and conversation creation actions do not participate in this mode. It has no GM participant-count limit.
DM/GM membership is intentionally not changed by this action.

The role link offers Member / Channel admin selection for materialized rows
when `canManageChannelRoles()` grants permission. Guest and System admin labels
remain read-only; a separate channel-role link preserves the permitted system administrator membership action. Role controls retain their
semantics. A pending mutation disables the editor and retains the canonical
role until the server responds and membership is refreshed. Permission changes
and successful role changes update only materialized rows, not the paged list.

Adds run sequentially through the shared `Backend::addChannelMembers()` batch, using `addChannelMember()` for each validated mutation. `UserProfileService::searchChannelMembershipCandidates()` owns the paired search and membership classification. A validated success updates canonical
membership and notifies the member list immediately. If a later addition fails, show the server error
and retain the failed/unsubmitted chips; retry must not resend successful additions. Closing the picker
stops further submissions without undoing an already submitted HTTP operation. Disconnect child
teardown callbacks before destroying the member-list dialog's derived state.

## Group message conversion

The shared conversation action menu offers **Convert to private channel…** for
GMs. The dialog obtains eligible destination teams from `GET /channels/{id}/common_teams`
and submits the chosen team, display name and URL name through
`POST /channels/{id}/convert_to_channel` (Mattermost 9.1+). The server enforces
permissions and returns the converted channel; errors leave the dialog editable.

Conversion changes the type and team but not the channel ID. Storage transfers
ownership of the existing `BackendChannel` from the GM collection to the team
collection. Its posts and live references are preserved. REST, `channel_updated`
and the account catalog reconcile the same transition idempotently; server-owned
sidebar categories and memberships are refreshed. An older cached category must
not display the converted channel as a DM or under the wrong team. Persistent
header menus update their action visibility on opening.

## Ownership and persistence

Creation helpers in `Backend` materialize successful server responses into `Storage` before invoking UI callbacks. Navigation then goes through `AppNavigationService`, so opening a newly created DM/GM/team channel follows the same sidebar admission and semantic-navigation path as every other open operation.

Do not add a second DM-only dialog path. Sidebar + actions, legacy TeamItem context menus, and other "start conversation" affordances should all enter through `UserSearchDialog::showConversationPicker()`.

`ChannelMemberDirectory` is the shared source for member count, page demand, search and role permissions/mutations; it uses the canonical Storage membership and profile records, not a second membership cache. The desktop view maps semantic role kinds to labels and handles only materialization and controls. Session/channel retirement invalidates pending callbacks.

`UserDiscovery` owns the reusable picker projection, remote search generations and GM hydration, exact/superset matching and DM/GM creation dispatch. The Widgets picker owns selection, participant chips, presentation and navigation; all channel/user identity remains in the canonical Storage catalog.

Creation and GM conversion use the same QtCore `ChannelNamePolicy` for URL name generation and validation in both the form and the submitting Backend. Existing display-name metadata editing remains separate from URL name generation.

Quick uses the same PublicChannelDirectory/ChannelMemberDirectory with a bounded sparse adapter. Team selection carries account identity. Public directory opening now completes on rejected membership or failed channel retrieval (empty ID), rather than relying on a UI timeout. Channel creation uses ChannelNamePolicy and the shared Backend creation callback with explicit server failure; successful response is canonicalized before navigation. Existing Widgets success callbacks remain compatible; device UX acceptance remains pending.

Quick conversation/member picker uses shared UserDiscovery and the existing sequential Backend::addChannelMembers batch. The view owns chips and bounded remote search results, existing conversation opening and group participant hydration. Existing membership is classified by shared server searches; successful invitations are removed from pending chips, failed/unsent remain for retry. Closing the picker destroys the batch receiver and stops the unsent suffix. Group creation now reports failure through optional callbacks, preserving Widgets success-only consumers. Quick chooses an account explicitly in merged Views. Device and authenticated multi-user acceptance pending.

Quick picker acceptance coverage uses the existing loopback member-server fixture and real Account composition: failed batch retains the unsent selection, successful retry excludes the completed prefix, and denied channel join/create complete without navigation. Exact projected existing conversation opens without another create request. Invite submission re-resolves effective permission. Search remains usable while directory pages are pending; Retry repeats the current search. Tests compile the frontend-independent picker/adapter in the existing desktop integration target, not a mock copy.

Desktop Channels-toolbar discovery follows the same explicit account scope as Quick in merged Views: per-account DM/GM and team joining, per-account/team public directory. Offline or hidden accounts cannot dispatch discovery; singleton Views retain the active team. Joining from a merged View must not change its scope.

Channel member directory uses `GET /users?in_channel=...&page=...&per_page=...`: Mattermost orders this endpoint by username by default; `sort=display_name` is rejected for channels (it is supported for groups), and `POST /users/search` has no sort field. Resolve the same page's membership records in a single `/channels/{id}/members/ids` batch, refreshing existing roles for an ordinary page; presence remains independent. Keep server ordering across pages. A complete single-page channel (up to 50) and the bounded search projection (up to 100 matches, both immediate cached and remote) share a case-insensitive locale-aware display-name fallback with a user-ID tie-break; skip sorting when already ordered. Never collect every page to sort a large channel. Search's cached preview is bounded to the same result limit. The existing loopback member-directory test now distinguishes username from display name and verifies both search stages and the multi-page server order. CI and live-server retest pending.

Directory dialogs put channel/team identity in the native window title and counters alongside the bottom filter label. The first row line uses natural name width, then the status emoji and text in remaining space; there is no reserved status column. Removal remains server-authorized for all target roles, with no client-side system-admin exception.

## Active Directory

Use Work profile in Settings, the Servers context menu or the first-login
wizard. The same editor is bound to one connected account at a time. Connect
and Disconnect act immediately. Save, OK or Finish commits changes to name
presentation, search and mail matching without reconnecting. Existing source
IDs are preserved. Automatic (new default) uses a validated surname-first
Russian full name in description, then displayName, then cn. Only validated
names can be shortened or reordered. Profiles keep the full name even when
chat authors and DMs use initials. The desktop DM header and its thread link
use the peer's session-local directory name and fall back to the server title.
Only visible headers request lookups. Never write the local name to the channel
or its persisted metadata. Description prefix search still requires
explicit selection of the Russian source and opt-in to directory search.
Enable only for an organization where Mattermost usernames correspond to domain
logins. Connect checks the current domain user first. The binding includes the
local account, normalized server path, authenticated user ID and AD DNS
domain. Switching the domain requires another explicit check. No separate
password, server-supplied LDAP host or cleartext fallback is supported.

The session owns the directory cache and preferences. Windows desktop builds
bundle ad-winldap.dll in the Runtime component by default. Disable it in
Plugins or omit it with -DMATTERLEAST_BUILD_AD_WINLDAP=OFF. Only the module
links the native directory libraries. WinLDAP calls run serially off the GUI thread.
Only the DNS controller for the current domain is used, over LDAPS with system
certificate validation and Negotiate. Referrals are disabled. Exact lookups
are batched by login. Additional contact details are requested for a profile.
The desktop card keeps Mattermost values first and shows only additional
directory values in labeled rows. Comparison ignores case, repeated spaces
and reversed first/last name order. Apply this to a copy on each refresh
so shared directory cache entries retain all fields. Manager and login
provenance remain visible even if their text matches another field.
The sidebar cache stores only positive login-to-name entries (display name,
common name and validated personal name). Version 1 stores the original
four-hour profile deadline. Names refresh on demand after 24 hours and
remain visible for up to 30 days from the last successful lookup, including
during a background refresh or a transport failure. A confirmed missing
login replaces the old name with a short negative entry. Saving the sidebar
never extends these deadlines. Profile details still expire after four hours.
The account identity, active provider and configured domain must match.
Provisional peers may display names by cached username but cannot trigger
directory requests. After login the same entries seed name resolution, with
the current name format applied. They never count as complete profile cards.
Organization details, phone, email, manual bindings and negative results stay
in memory. Directory values never replace server fields.
In-flight native calls can finish after disable, but their results are discarded.

Optional conversation search sends prefixes to the domain after 850 ms and
up to ten exact matching logins to the bound Mattermost users/usernames API.
Only active Mattermost identities may be selected. Search results augment
ordinary discovery by ID and do not create channels. With description as
the name source, enable search only if the domain indexes description.
The design follows [MatterFlow for Windows](https://github.com/Bedmah/MatterFlow/blob/559a5aa9e2ad801427d5f31acfa419186d6cb9fb/Docs/Windows/AD.md).

A profile can override its domain login for the current session. An empty
override restores automatic matching. Optional work-email fallback is limited
to opened profiles without a manual override and without an exact login hit.
Only one unambiguous email match is accepted and labelled. It never changes
the automatic login mapping. A manager's display name is read by a separate
base-scope lookup only for a DN under the same domain.

### Linux desktop

The optional `matterleast-ad-openldap` native plugin supplies the same account
action and local directory data on Linux. The regular desktop has no direct
LDAP or Kerberos dependency. Build the module with
`-DMATTERLEAST_BUILD_AD_OPENLDAP=ON` and install the Directory component.
On Debian build with libldap-dev (OpenLDAP 2.5+), libkrb5-dev, libsasl2-dev
and pkg-config. Install libsasl2-modules-gssapi-mit at runtime. On RPM
systems use cyrus-sasl-gssapi. Normal plugin signature policy applies.

Enable the plugin in Settings → Plugins and opt in per connected account
under Work profile → Connect directory. An existing MIT Kerberos
credential cache with a valid TGT is required. Check the session with
`klist`. MatterLeast never requests a domain password. Domain membership
alone does not guarantee a ticket. The single-component principal must match
sAMAccountName and the Kerberos realm must correspond to the AD DNS domain.
The plugin looks up the domain controller SRV records in corporate DNS and
tries at most two in-domain targets on LDAPS port 636. The issuing CA must
be trusted by OpenLDAP and the controller name must appear in the certificate
SAN. SASL GSSAPI with TLS endpoint channel binding is mandatory. Set
`maxssf=0` on this LDAPS connection because AD disallows a second SASL
integrity or encryption layer over TLS. No local or remote LDAP URL is accepted.

Disabling the plugin clears in-memory names and cancels pending delivery.
The account opt-in persists for reactivation. Disabling the account option
itself removes the binding. A changed realm needs a new check. If verification
fails, ordinary Mattermost identity and conversation search remain available.
