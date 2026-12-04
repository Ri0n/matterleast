# B6 — feature parity and optional capabilities
Status: implementation in progress; B6.1 major parity paths implemented, CI/device acceptance pending. [Roadmap](../android-architecture-plan.md).

## Existing / preserve
Core controllers from A2–A8, desktop plugins and ABI unchanged. [Calls architecture](../calls-architecture.md), [plugins](../plugins.md), [agent AI](../agent-thread-ai.md). Calls not required for first usable APK (maintainer decision). Do not port desktop windows or enable arbitrary native plugins on Android.
## Target and sequence
B6.1 parity matrix for saved/drafts/search/recent mentions, categories, membership, profiles/status, polls, forwarding, settings, emoji and server dialogs. Build independent QML pages with shared controllers and existing command APIs; mark unsupported capabilities explicitly.
B6.2 Calls feasibility: audit existing GStreamer provider, signaling, account-aware user lookup, Android native packaging/toolchain, audio focus/routes, mic/camera/screen permissions. Decide reuse or separate provider with actual evidence; UI independent of desktop CallsWindow, explicit bundled allowlist if feasible. No required Calls dependency in basic APK.
B6.3 optional ACP/MCP, spellcheck and integrations only after feasibility and priority review. Desktop updater/snow/tray remain desktop. B6.4 device parity tests and update matrix with supported/deferred/missing states. Pending.

## Implementation checkpoint — PR #479

| Capability | Status |
| --- | --- |
| Profiles, presence, custom status / server recent statuses | Implemented, device acceptance pending |
| Sidebar category create/rename/delete/mute/read/sort/reorder/move | Implemented; per-channel manual position drag/reorder and combined-view sorting parity still open |
| Public team discovery/join | Implemented, inherited first-page limit (200) |
| Group DM conversion | Implemented using canonical live channel reconciliation |
| Structured attachment and blocks rendering | Shared desktop/core projection; plain button actions, not select/dynamic actions |
| Matterpoll create/vote/results/management | Implemented via shared backend and server UI service; authenticated acceptance pending |
| Server interactive dialogs | Static fields and confirmation; dynamic data sources unsupported |
| Transient server notices | Only current exact account/channel/root; no persistent cache |
| Advanced settings, team/DM hide-removal, user groups, message priority | Outstanding |
| Native Android notifications/push | Separate B5 gate, not implemented here |
| Calls / bundled native provider | Feasibility and separate integration still outstanding |
| ACP/MCP/spellcheck and other optional capabilities | Deferred until explicit feasibility/priority |
| LongList random-thumb generations, device/performance acceptance | Separate B3/B7 gates |

The previous profile-only Android APK succeeded on 3019fca0. Later intermediate CI runs were superseded by new branch commits; do not treat them as passed. Latest full branch verification and real authenticated device acceptance remain open. No local Qt SDK or network checkout was available in the remote editing environment.
