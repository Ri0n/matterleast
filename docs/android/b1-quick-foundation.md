# B1: Qt Quick foundation

Status: initial build/device foundation accepted in #473; green CI and maintainer real-phone smoke. Release/lifecycle gates remain separate.
- Start from Phase A merge #472, use separate integration branch `feat/android-quick`.
- Qt Quick is selected by the Android toolchain or explicit host development option `MATTERLEAST_BUILD_QUICK_FRONTEND=ON`; default desktop continues to use Widgets and never discovers Quick.
- QGuiApplication owns the existing ApplicationRuntime and exposes its real AccountListModel. QML engine is destroyed before runtime. No duplicated account storage. Native MatterLeast plugins are excluded; Android builds select static qca-android. Initial QtKeychain uses the existing locked 0.17.0 sources, no plaintext fallback.
- Initial Android toolchain follows QCA/AnyKeep: Qt 6.12.0, NDK r27c, arm64-v8a and API 28. Package ID is provisional for debug builds, not a publication decision.
- Original QML and supporting Quick/C++ UI code is MIT for future Psi reuse; see [licensing](licensing.md). The existing canonical text is in `LICENSES/MIT.txt`.
- Classic bubble layout: outgoing right, incoming left, constrained width, sender for incoming messages, time and explicit sending state. System palette, plain text until Markdown integration. Preview is deliberately labeled and has only four static examples; not a history implementation. The actual timeline will use LongListCore and Account::createPostSource per B3, not this sample.
- The next slice adds real login and text messaging in [B2/B3 basic text client](b2-basic-text-client.md). Android TLS binaries use a pinned checkout. Device verification, complete lifecycle, push, and release are still pending.
- Host development: configure with `-DMATTERLEAST_BUILD_QUICK_FRONTEND=ON -DMATTERLEAST_USE_KEYCHAIN=ON -DBUILD_TESTING=OFF` using Qt >= 6.8; build target `matterleast-mobile`.

## B7 optimized APK builds

The Android APK workflow defaults to Release on PRs, pushes and manual runs;
select Debug explicitly in workflow dispatch for debugging. Native CMake and Qt
Android deployment types agree, and unsigned Release output is aligned and signed
by the existing project keystore script, exactly as Debug was. The Firebase
variant uses the selected build type too. Package name and versionCode policy
remain unchanged; versionName follows the project version (manual override or
0.0.0 CI default). No new signing credentials or ABI. CI checks the actual APK
manifest, architecture and app ELF debug sections and logs package size. Do not
strip or remove required Qt/media plugins to reach an arbitrary size target.
The pinned NDK must also be visible at its SDK side-by-side revision path:
AGP otherwise packaged all native libraries without stripping on the CI runner.
Android Release additionally removes DWARF at link time, including static
library objects; Debug and RelWithDebInfo are unaffected. Keep the final APK
inspection mandatory even when Gradle reports a successful build.
Physical-device install-over-Debug, login, calls and media are pending. See
[maintainer workflow](../maintainer-workflow.md) for invocation.
