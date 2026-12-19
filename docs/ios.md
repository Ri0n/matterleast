# Experimental iOS device build on Linux

Already have an IPA? [Install MatterLeast from Linux and renew the signature](ios/install-from-linux.md).

The iOS target uses the Qt Quick frontend in `sources/mobile` with the same accounts, chat models, translations and CA bundle. The target is an arm64 iPhoneOS app for iPhone and iPad, with a default deployment target of iOS 18. The build uses static Qt, QtKeychain and the bundled QCA OpenSSL provider. Qt Network uses Secure Transport. Qt Multimedia uses the native Darwin plugin without FFmpeg. Native desktop extensions are disabled.

## Verification boundaries

The Ubuntu jobs in `.github/workflows/ios-linux.yml` verify the checksums and static libraries of the Qt device kit and exercise the IPA packager using disposable Mach-O executables. The negative case must reject an arm64 simulator executable. The Linux Quick smoke test builds the shared client and loads its embedded QML. These checks can run without an Apple SDK. They do not test the iOS ABI of the client, UIKit, device login, saved sessions, media or suspension.

## Building an unsigned IPA

Use an isolated Linux machine authorized for the installed SDK. Apple's [developer agreement](https://developer.apple.com/support/terms/) restricts Apple SDK use to Apple-branded computers. The experimental Ubuntu job downloads a modified third-party SDK. It does not cache the SDK itself or publish it, and has no signing identity or provisioning profile. Check the terms for your environment before running it.

## SDK integrity

The [reference run](https://github.com/Ri0n/matterleast/actions/runs/50402196045) used Xcode 26.0.1 (17A400) on macos-15-intel, iPhoneOS 26.0 (23A339). Only paths and hashes were transferred to Ubuntu. The digest covers the sorted JSON map of relative paths to SHA-256 of file contents or symlink targets, excluding archive metadata. It is a local measurement, not an Apple-published checksum.

| Source | Entries | Manifest SHA-256 |
| --- | ---: | --- |
| Xcode | 8920 | `ae41aa5d20583db6cee44aa894a771ed141a9ba7412678ae2ee4f6bdcebead4e` |
| xybp888/iOS-SDKs at `e006ed40fc54e646622695c057bf430cc4babd57` | 11815 | `c2418407fc012ced74bd0a477db84446785abc47566fc256ce4d4ffc6db5a224` |

8341 entries agree, 579 linker stubs differ, 2895 stubs are extra and none are missing. All headers match. Pinning the mirror digest detects further changes but cannot establish that the linked symbols are available on a device. Release assets carry the unsigned suffix. Treat them as experimental until tested on hardware. To repeat the comparison, run `python3 scripts/ios/sdk.py "$(xcrun --sdk iphoneos --show-sdk-path)" write reference.json` on the reference Mac, then `python3 scripts/ios/sdk.py "$IOS_SDK" compare reference.json` on Linux. A mismatch returns a nonzero exit status.

## Local prerequisites

Provide an iPhoneOS SDK with UIKit, libc++ headers and system library stubs. Use the original directory name beginning with `iPhoneOS`. Install a matching **Linux** Qt 6.12.1 host including Qt Quick, Linguist tools, Multimedia and WebSockets. Install CMake 3.28 or later, Ninja, Clang, LLD with the Darwin linker, LLVM tools including llvm-readobj, Git, Make, Perl, Python 3, curl, 7-Zip, file and librsvg2-bin. Ensure the LLVM bin directory is on PATH. Use absolute prefixes without spaces.

Run from a clean checkout after exporting `IOS_SDK` and `QT_HOST_PATH`. The following installs dependencies in a new temporary directory.

```bash
set -eu
deps=$(mktemp -d)
export QT_IOS="$deps/qt-ios" IOS_SSL="$deps/openssl"
bash scripts/ios/fetch-qt.sh
bash scripts/ios/openssl.sh
bash scripts/ios/build.sh
```

The experimental device job runs on ubuntu-24.04 for stable releases or by manual dispatch with **Build an unsigned IPA** enabled. Pull requests do not run the device job. The reference workflow runs manually on a Mac to remeasure the Xcode SDK.

The output is `dist/matterleast-<version>-ios-arm64-unsigned.ipa`. The packager checks the device platform, minimum OS, architecture and load commands before archiving the bundle under `Payload/`. For device testing, sign the app separately with a matching identifier and provisioning profile. The archive is unsuitable for direct installation or App Store submission.

## Simulator integration

Dispatch **iOS integration** manually. Ubuntu cross-compiles the pinned Mattermost Team Edition server for Darwin x86_64 and verifies the PostgreSQL archive. The Intel Mac job runs both services on loopback alongside the iOS 18 simulator. It uses a fresh database, an ephemeral password and no external service credentials. Only the server binaries and resources move between runners.

The seed script creates a team, a channel and a post with a random suffix, then logs out. The simulator starts with an empty app sandbox, checks SQLite and Qt TLS availability, verifies that switching to token mode clears the password, then submits the real login form in password mode. It must find the generated channel ID in the sidebar, select it and display the expected post in a visible message bubble. The workflow captures the channel screen and tears down both services. No test code or fixture data is included in the device IPA.

This checks HTTP login on loopback with software rendering. It does not verify a TLS handshake, persistent sign-in or device graphics.

## Device work remaining

Verify startup and navigation on both device families, keyboard and safe areas, login persistence, TLS, attachment pickers, microphone permission, background and foreground reconnect. Android push, background services and the Android Calls adapter do not run on iOS. APNs, native call handling and distribution signing remain separate work.
