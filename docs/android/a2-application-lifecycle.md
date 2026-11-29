# A2 — application lifecycle and accounts
Status: planned. [Roadmap](../android-architecture-plan.md).

## Existing and findings
MattermostApplication : QApplication in sources/main.cpp already owns AccountManager, PluginManager, MigrationManager; also owns tray, MainWindow, login dialogs and callbacks for startup/restore/profile changes/teardown. AccountManager, AccountListModel, WorkspaceTreeModel, ViewNavigationSession already separate a substantial portion of state. AccountManager manages retry and replay, including Linux netlink and Qt network change handling. See [multi-server workspaces](../multi-server-workspaces.md), [navigation](../navigation-tabs.md), [network transport](../network-transport.md), [session restoration](../session-restoration-lazy-threads.md).

## Preserve
One account session/Backend per active account; overlapping views do not reconnect. Stable account ID, profile suspension ordering, keyring migration, retries, resync, account-scoped callbacks, destroy dependent consumers before Storage. Existing settings schema and migration versions. No new account manager or application singleton required.

## Target and modifications
Application runtime owns/configures services, startup/migration/restoration/shutdown and emits data/state/requests for authentication or errors. Desktop shell owns QApplication, MainWindow/tray and login dialog; later mobile and terminal shell compose runtime independently. Login workflow uses existing AccountManager candidate APIs; dialog is input/output only. Separate configuration and validation from dialog layout. Inventory all main.cpp methods/callbacks and assign owners; make minimal moves first, not blanket rewrite. Move GUI activity detection to adapter; shared policy accepts explicit activity/foreground/network input. Linux netlink only on applicable targets. Secure storage no plaintext fallback; examine platform credential backends in A3/B2.
## Sequence and checks
A2.1 characterize startup/migration/teardown with fake transport; A2.2 extract runtime + shell bindings, preserve callback order; A2.3 login/profile workflows; A2.4 activity/network adapters. Tests under QCoreApplication: zero accounts, independent restores with failure, cancellation/logout during reconnect, same-server distinct identities, overlapping views, stale callbacks, shutdown. Retain LoginBootstrapTest, BackendMultiServerLoginTest, account/workspace tests; manual desktop restore and switching. Pending.
