# B1: Qt Quick foundation

Status: initial build implementation; Android CI and device smoke pending.
- Start from Phase A merge #472, use separate integration branch `feat/android-quick`.
- Qt Quick is selected by the Android toolchain or explicit host development option `MATTERLEAST_BUILD_QUICK_FRONTEND=ON`; default desktop continues to use Widgets and never discovers Quick.
- QGuiApplication owns the existing ApplicationRuntime and exposes its real AccountListModel. QML engine is destroyed before runtime. No duplicated account storage. Native MatterLeast plugins are excluded; Android builds select static qca-android. Initial QtKeychain uses the existing locked 0.17.0 sources, no plaintext fallback.
- Initial Android toolchain follows QCA/AnyKeep: Qt 6.12.0, NDK r27c, arm64-v8a and API 28. Package ID is provisional for debug builds, not a publication decision.
- Original QML and supporting Quick/C++ UI code is MIT for future Psi reuse; see [licensing](licensing.md). The existing canonical text is in `LICENSES/MIT.txt`.
- Classic bubble layout: outgoing right, incoming left, constrained width, sender for incoming messages, time and explicit sending state. System palette, plain text until Markdown integration. Preview is deliberately labeled and has only four static examples; not a history implementation. The actual timeline will use LongListCore and Account::createPostSource per B3, not this sample.
- B1 does not implement login forms, real conversation navigation, TLS deployment verification, Android activity/back integration beyond basic StackView, push, or a release. No fake network operations. Verify the debug APK, real device and desktop CI before acceptance.
- Host development: configure with `-DMATTERLEAST_BUILD_QUICK_FRONTEND=ON -DMATTERLEAST_USE_KEYCHAIN=ON -DBUILD_TESTING=OFF` using Qt >= 6.8; build target `matterleast-mobile`.
