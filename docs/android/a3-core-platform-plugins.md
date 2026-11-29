# A3 — core GUI dependencies and platform services
Status: planned. [Roadmap](../android-architecture-plan.md).

## Existing and findings
Backend is QObject; BackendUser.h contains QPixmap avatar. AvatarImage, emoji registry, BackendChannelDisplay and ServerUiService/ServerDialogsMap need include and call-site audit. AttachmentService/AttachmentUploadService, PostRepository and cache already own network/data. PluginManager application-scoped, exposes both QAction menu/attachMainWindow and Calls methods; API has separate ConversationMenuInterface/MainWindowOverlayInterface and CallsHost/Provider. AccountNotifications currently accepts a QWidget callback. See [plugins](../plugins.md), [Calls](../calls-architecture.md), [emoji](../emoji-resolution.md), [post cache](../post-cache.md).

## Preserve
No network/cache rewrites, no duplicate downloads or avatar cache, no changes to on-disk state, credentials, signing, desktop SDK ABI. Existing per-account emoji identity/rating and image lifetime preserved. Existing public plugin API remains compatible; not every plugin must run on every frontend.

## Target and changes
- Core handles opaque IDs, bytes/paths/metadata, availability and transport. Optional graphical support owns rasterization QImage/QPixmap, theme-dependent rendering. Audit avatar image callers; avoid copies of large data or moving an entire backend to QtGui just for avatars.
- Server dialog event/data and validated submission stay in shared services; frontend renders and handles prompt. Separate file/cache/export orchestration from file dialog, clipboard, platform path/URI and external viewer. Cancellation and error routing exact account/session.
- Split shared plugin runtime/registry, nonvisual accessors and account-scoped Calls state from desktop menu/overlay adapters; existing interface implementations remain in desktop host where appropriate. No speculative new SDK interfaces, no ABI changes. Optional unavailable capabilities explicit. Keep X11/DBus, updater and Qite GUI dependencies outside headless targets; inspect QtKeychain/QCA transitive target graph.
## Sequence and checks
A3.1 inventory and data/graphics split; A3.2 server dialogs and file platform boundary; A3.3 plugin runtime/adapters; A3.4 link guard. Unit tests under QCoreApplication for metadata/cache, attachment cancellation and repeat open, account teardown; desktop avatar and emoji visual tests, plugin host/calls tests and package SDK smoke at milestone. Document each exception/removal before code. Pending.
