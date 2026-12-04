# B5 — Android lifecycle and notifications
Status: investigation planned after A9/B1. [Roadmap](../android-architecture-plan.md), [A2](a2-application-lifecycle.md), [A8](a8-remaining-ui-services.md).

## Existing
AccountManager retries/resyncs; shared notification policy and semantic targets extracted in A8. Desktop tray/DBus is not Android delivery. AnyKeep AndroidPlatformServices and packaging are reference patterns. Android process may be suspended/killed; a WebSocket alone cannot guarantee background delivery.
## Target / changes
Investigate current Mattermost server push APIs/provider constraints (official and self-hosted server, authentication, FCM/privacy, message payload and server versions) and Android background/notification/foreground-service restrictions before selecting delivery. Document observed server behavior and limitations, not speculative claims. Use Android notification channels, runtime permissions, account-scoped pending intents and secure storage. Lifecycle adapter reports foreground/resume/network changes; shared account runtime restores profile and resyncs, never duplicate sessions. No unnecessary wake lock or polling, no persistent service without explicit product justification. No false read acknowledgement on incidental initial viewport.
## Sequence / checks
B5.1 feasibility matrix and decision with maintainer; B5.2 lifecycle and foreground notifications; B5.3 selected background/push transport if feasible; B5.4 process death, permissions denied, VPN loss, resume, muting, account switch, notification routing, dedup, read consistency. Record actual delivery guarantees and supported setups before release. Pending.

## Foreground/suspend checkpoint

Quick reports application-active transitions through MobileController. On deactivation, stop read checkpoint scheduling, release typing subscriptions, cancel active voice recording, save the last legitimate viewport bookmark, flush the ordinary draft through DraftService and persist ViewNavigationSession. Resume reuses AccountManager::onNetworkChanged and retained sources; only already-observed read evidence can resume the checkpoint timer. No new sockets, background polling or foreground service. The C++ observation and typing handlers also reject inactive views, independently of the QML gate. Native permission/dialog transitions and real process-death behavior still require device verification. Notification delivery and push feasibility remain open; no background delivery guarantees.
