# Frequently asked questions

## Linux: Why does MatterLeast ask me to log in again after restarting?

MatterLeast uses the platform credential store through QtKeychain to save
session tokens and protect the local encryption key. If the store is missing,
locked or inaccessible, session persistence and encrypted local message
persistence may be unavailable. MatterLeast does not fall back to writing new
secrets in plaintext.

### Which keyring do I need?

- **KDE Plasma:** the system KWallet service is normally sufficient.
- **GNOME:** GNOME Keyring is normally available in the desktop session.
- **XFCE, other lightweight desktops and window managers:** a Secret Service
  provider may need to be installed and configured separately. GNOME Keyring
  works without the GNOME desktop. An existing compatible provider, such as
  KeePassXC with Secret Service integration enabled and its database unlocked,
  can also be used.

For the Linux AppImage, QtKeychain and libsecret are included alongside
a matching GLib/GObject/GIO runtime. The Secret Service daemon itself runs
on the user's D-Bus session bus; it is not bundled. KWallet is accessed through D-Bus, not by loading
the host's KDE/Qt libraries into the application. Installing a separate system
QtKeychain package is not required for the AppImage.

### How do I set this up on Arch Linux with XFCE?

If you do not already have a working Secret Service provider, install GNOME
Keyring and libsecret:

```sh
sudo pacman -S --needed gnome-keyring libsecret
```

On Debian/Ubuntu, the equivalent packages (including the diagnostic tool) are:

```sh
sudo apt install gnome-keyring libsecret-1-0 libsecret-tools
```

Log out of your desktop session and log in again. Open MatterLeast as your
normal desktop user, not with sudo. The keyring may ask you to create or unlock
a collection. For automatic unlocking at login, see your distribution's
instructions for the display manager and PAM; do not remove the keyring
password just to suppress a prompt.

See [GNOME Keyring on ArchWiki](https://wiki.archlinux.org/title/GNOME/Keyring)
and [KWallet on ArchWiki](https://wiki.archlinux.org/title/KWallet).

### How can I check whether Secret Service works?

Run these commands from a terminal in the same desktop session as MatterLeast:

```sh
busctl --user introspect org.freedesktop.secrets /org/freedesktop/secrets
```

This checks the D-Bus interface, but does not establish that the collection
can be unlocked or written to. On a libsecret-based setup, test a harmless
temporary entry (not a real password or token):

```sh
test_id="matterleast-test-$$"
printf '%s' test | secret-tool store --label='MatterLeast test' app "$test_id"
secret-tool lookup app "$test_id"
secret-tool clear app "$test_id"
```

The lookup should print `test`. The final command removes the temporary
entry. If the test fails, check that the session bus, Secret Service provider
and unlocked collection are available. This test does not exercise the native
KWallet backend used by QtKeychain in some KDE configurations.

### Secret Service works, but the AppImage still cannot save my session

Start the AppImage from a terminal and reproduce the problem. To investigate
whether libsecret can be loaded, use the following command with your actual
AppImage filename:

```sh
LD_DEBUG=libs ./matterleast-linux-x86_64.AppImage 2>&1 | grep -Ei 'libsecret|keychain|undefined symbol|version .*not found'
```

Look for the resolved library path or loader errors. QtKeychain loads
libsecret dynamically, so it need not appear among ordinary link-time
dependencies. Current AppImages include it. Older builds could load the host
libsecret/GObject against an older bundled GLib, producing an undefined
symbol such as g_string_copy; upgrade the AppImage in that case.
A successful load does not guarantee that Secret Service is available. The loader trace is not required when using
the native KWallet backend.

If reporting a bug, include your distribution, desktop environment, MatterLeast
version, package type, keyring provider, relevant error messages and the
result of the temporary-entry test. Review logs before sharing them and remove
tokens, passwords, server addresses and other private data.

Do not delete your existing keyring or MatterLeast encryption key as a
troubleshooting step: it may contain unrelated credentials or be needed to
decrypt existing local data.
