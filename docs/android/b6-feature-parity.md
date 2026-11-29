# B6 — feature parity and optional capabilities
Status: planned. [Roadmap](../android-architecture-plan.md).

## Existing / preserve
Core controllers from A2–A8, desktop plugins and ABI unchanged. [Calls architecture](../calls-architecture.md), [plugins](../plugins.md), [agent AI](../agent-thread-ai.md). Calls not required for first usable APK (maintainer decision). Do not port desktop windows or enable arbitrary native plugins on Android.
## Target and sequence
B6.1 parity matrix for saved/drafts/search/recent mentions, categories, membership, profiles/status, polls, forwarding, settings, emoji and server dialogs. Build independent QML pages with shared controllers and existing command APIs; mark unsupported capabilities explicitly.
B6.2 Calls feasibility: audit existing GStreamer provider, signaling, account-aware user lookup, Android native packaging/toolchain, audio focus/routes, mic/camera/screen permissions. Decide reuse or separate provider with actual evidence; UI independent of desktop CallsWindow, explicit bundled allowlist if feasible. No required Calls dependency in basic APK.
B6.3 optional ACP/MCP, spellcheck and integrations only after feasibility and priority review. Desktop updater/snow/tray remain desktop. B6.4 device parity tests and update matrix with supported/deferred/missing states. Pending.
