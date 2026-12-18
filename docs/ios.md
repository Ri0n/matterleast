# Experimental iOS device build on Linux

The iOS target uses the Qt Quick frontend in `sources/mobile` with the same accounts, chat models, translations and CA bundle. The target is an arm64 iPhoneOS app for iPhone and iPad, with a default deployment target of iOS 17. The build uses static Qt, QtKeychain and the bundled QCA OpenSSL provider. Qt Network uses Secure Transport. Native desktop extensions are disabled.

## Verification boundaries

The Ubuntu jobs in `.github/workflows/ios-linux.yml` verify the checksums and static libraries of the Qt device kit and exercise the IPA packager using disposable Mach-O executables. The negative case must reject an arm64 simulator executable. The Linux Quick smoke test builds the shared client and loads its embedded QML. These checks can run without an Apple SDK. They do not test the iOS ABI of the client, UIKit, device login, saved sessions, media or suspension.

## Building an unsigned IPA

Use an isolated Linux machine authorized for the installed SDK. Apple's [developer agreement](https://developer.apple.com/support/terms/) restricts Apple SDK use to Apple-branded computers. No Apple SDK, signing identity or provisioning profile is downloaded, cached or published by this workflow.

Provide an iPhoneOS SDK with UIKit, libc++ headers and system library stubs. Use the original directory name beginning with `iPhoneOS`. Install a matching **Linux** Qt 6.12.1 host including Qt Quick, Linguist tools, Multimedia and WebSockets. Install CMake 3.28 or later, Ninja, Clang, LLD with the Darwin linker, LLVM tools including llvm-lipo, Git, Make, Perl, Python 3, curl, 7-Zip, file and librsvg2-bin. Ensure the LLVM bin directory is on PATH. Use absolute prefixes without spaces.

Run from a clean checkout after exporting `IOS_SDK` and `QT_HOST_PATH`. The following installs dependencies in a new temporary directory.

```bash
set -eu
deps=$(mktemp -d)
export QT_IOS="$deps/qt-ios" IOS_SSL="$deps/openssl"
bash scripts/ios/fetch-qt.sh
bash scripts/ios/openssl.sh
bash scripts/ios/build.sh
```

For Actions, use a dedicated ephemeral runner with labels `self-hosted`, `linux`, `ios-cross` and the same environment. Once the workflow is on master, dispatch **iOS on Linux** from master and enable **Build an unsigned IPA**. Pull requests never execute the device job. The workflow uses no macOS runner.

The output is `dist/matterleast-<version>-ios-arm64-unsigned.ipa`. The packager checks the device platform, minimum OS, architecture and load commands before archiving the bundle under `Payload/`. For device testing, sign the app separately with a matching identifier and provisioning profile. The archive is unsuitable for direct installation or App Store submission.

## Device work remaining

Verify startup and navigation on both device families, keyboard and safe areas, login persistence, TLS, attachment pickers, microphone permission, background and foreground reconnect. Android push, background services and the Android Calls adapter do not run on iOS. APNs, native call handling and distribution signing remain separate work.
