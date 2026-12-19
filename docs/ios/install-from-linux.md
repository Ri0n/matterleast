# Install MatterLeast on an iPhone or iPad from Linux

You need iOS or iPadOS **18 or later**, a Linux computer, a USB data cable and a free Apple Account. You can sign the experimental MatterLeast IPA yourself without a Mac or a paid Apple Developer membership.

**Plan to refresh every six days.** Apple's [free provisioning profiles](https://developer.apple.com/help/account/basics/about-your-developer-account) expire after seven days. Set a reminder so the app keeps opening. A free account allows three development apps per device, including SideStore if you use it.

Choose one method before installing MatterLeast.

- **[iloader over USB](#install-and-renew-over-usb)** is the shortest path for a first test. Use Linux again each time you renew.
- **[SideStore](#renew-on-the-device-with-sidestore)** takes more setup but lets you renew over Wi-Fi on the device. It requires a local VPN during installation and refresh.

## Get the IPA

In [GitHub Releases](https://github.com/Ri0n/matterleast/releases), expand **Assets** for a stable release that includes `matterleast-<version>-ios-arm64-unsigned.ipa`. Keep the IPA intact. Older releases and nightly builds may have no IPA.

If no release has one yet, a maintainer can run [iOS on Linux](https://github.com/Ri0n/matterleast/actions/workflows/ios-linux.yml) with **Build an unsigned IPA on Ubuntu** enabled. Sign in to GitHub, download the **matterleast-ios-arm64-unsigned** artifact from the completed run and extract the outer ZIP once. See the [build notes and SDK comparison](../ios.md) for how this build is produced and tested.

## Prepare Linux

1. Install `usbmuxd` with your distribution's package manager. On Debian and Ubuntu, run `sudo apt install usbmuxd libimobiledevice-utils`.
2. Download [iloader](https://github.com/nab138/iloader/releases/latest) from its official releases. Choose the DEB, RPM or AppImage for your computer. For an AppImage, mark it executable before opening it.
3. Unlock the device, connect it by USB, tap **Trust** and enter the device passcode. If iloader cannot see it, check the cable and run `idevicepair pair` followed by `idevicepair validate` on Linux.
4. Open iloader, sign in with the Apple Account you will use for signing and select your device. Keep using the same signing account. If prompted to revoke an existing certificate, check which other apps depend on it before proceeding.

## Install and renew over USB

1. In iloader, choose **Import IPA**, select the MatterLeast IPA on Linux and complete the installation.
2. On first install, [enable developer apps](#enable-developer-apps) on the device. Open MatterLeast and sign in to your Mattermost server.
3. **Before day seven**, reconnect the device and repeat **Import IPA** with the same account and IPA. To update MatterLeast, choose the newer IPA instead. Leave the installed copy in place and keep the same bundle identifier to help preserve local data.

If the app has already expired, repeat the USB installation over the existing copy. Deleting it first can remove local settings and unsent drafts.

## Renew on the device with SideStore

1. Connect the device to Wi-Fi. Follow the [SideStore prerequisites](https://docs.sidestore.io/docs/installation/prerequisites) to install **LocalDevVPN** from the App Store and allow its VPN configuration.
2. In iloader on Linux, choose **Install SideStore (Stable)**. Once installed, [enable developer apps](#enable-developer-apps) on the device.
3. Connect LocalDevVPN, open SideStore and sign in with the same Apple Account. In **My Apps**, tap the day counter beside **SideStore** to complete its [first refresh](https://docs.sidestore.io/docs/installation/install).
4. Save the MatterLeast IPA in **Files** on the device. In SideStore, tap **My Apps → +**, select the IPA and wait for installation. Open MatterLeast.
5. **Before day seven**, connect to Wi-Fi and LocalDevVPN, then refresh **both SideStore and MatterLeast** in **My Apps**. Check that both day counters reset. You can disconnect LocalDevVPN afterwards. To install a newer version, import the new IPA through **+** again.

If SideStore itself expires, reconnect to Linux and reinstall SideStore with iloader using the same account. Refresh SideStore first, then MatterLeast. If pairing fails after an OS update, follow the [pairing recovery guide](https://docs.sidestore.io/docs/advanced/pairing-file). Keep pairing files private.

## Enable developer apps

1. On the iPhone or iPad, go to **Settings → General → VPN & Device Management**. Under **Developer App**, select your signing account, tap **Trust** and follow the prompts, including **Allow & Restart** if shown.
2. Go to **Settings → Privacy & Security → Developer Mode**, turn it on, restart and confirm after unlocking. If the option is missing, complete the first installation and check again.

Only trust a signing identity you recognize. These steps apply to the personally signed build. The Apple Account used for signing is separate from your Mattermost login.
