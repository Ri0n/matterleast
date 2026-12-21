# Linux terminal frontend

The opt-in Linux client now selects isolated storage at startup (P02).
Normal interactive startup still reports that account access is pending.
The transport probe does not load an account.

## Local profiles

`matterleast-tui` selects `default`. Use `matterleast-tui --profile lab-a`
for a second profile. Names must match `[a-z0-9][a-z0-9_-]{0,31}` in full.
Invalid or repeated names exit with status 2 before opening the tty.

Call `StorageProfile::installTerminal` once on the application thread before
constructing settings, resolving paths or requesting secrets. First access to
`current()` freezes the selection. Existing clients retain their original
identities. Never import or probe the desktop profile on TUI startup.

* Qt organization `matterleast-tui` and application `MatterLeastTui-<name>`
  separate MLOptions, app data and caches. Organization fallbacks are disabled.
* Temporary files live under app-local data in `tmp`. Default downloads use
  `MatterLeastTui/<name>` below the downloads directory.
* QtKeychain uses service `io.github.Ri0n.MatterLeast.Tui.<name>` and prefixes
  both session and local content keys with `tui/<name>/`, including legacy lookups.
  A headless session needs a usable secret service for persistent credentials.
  There is no plaintext fallback.

Local separation does not isolate server-side changes such as read receipts.
Same-profile process exclusion is pending (P03).

## Build and test

Use a separate build directory and install Termpaint development files (target 0.3.0),
the Qt 6 headless runtime dependencies and LinguistTools.

```sh
cmake -S . -B build-tui -G Ninja -DMATTERLEAST_BUILD_TUI=ON -DBUILD_TESTING=ON
cmake --build build-tui
ctest --test-dir build-tui -L terminal --output-on-failure
```

`terminal-storage` starts fresh processes with a temporary home. To also test
token deletion and content key persistence with an isolated D-Bus session,
install dbus and gnome-keyring and run
`ML_TEST_KEYRING=1 ctest --test-dir build-tui -R '^terminal-storage the runtime-only dependency boundary and embedded translations.
Quick, headless-only modes and Calls cannot be combined with this option.
QtKeychain remains supported without a display.

The driver uses one Qt event loop, a separately opened foreground tty, nonblocking
writes and one pending replacement label. Only trusted test labels are rendered.
The probe exercises decoder callbacks, fragmented input, paste, backpressure,
resize, Escape and SIGTERM with a real PTY. Signal handling is probe-local until
the production shell owns shutdown. The production entry point must not enter
raw mode before it can handle termination and suspension. SSH, tmux, real account
startup and job control remain unverified.

The initial [Ubuntu 24.04 probe](https://github.com/Ri0n/matterleast/actions/runs/50856850110/job/156967949070)
passed with Termpaint 0.3.0-3 and Qt 6. The installed binary linked Termpaint
without QtGui. This verifies the PTY boundary only.
 --output-on-failure`.

The client uses the runtime-only dependency boundary and embedded translations.
Quick, headless-only modes and Calls cannot be combined with this option.
QtKeychain remains supported without a display.

The driver uses one Qt event loop, a separately opened foreground tty, nonblocking
writes and one pending replacement label. Only trusted test labels are rendered.
The probe exercises decoder callbacks, fragmented input, paste, backpressure,
resize, Escape and SIGTERM with a real PTY. Signal handling is probe-local until
the production shell owns shutdown. The production entry point must not enter
raw mode before it can handle termination and suspension. SSH, tmux, real account
startup and job control remain unverified.

The initial [Ubuntu 24.04 probe](https://github.com/Ri0n/matterleast/actions/runs/50856850110/job/156967949070)
passed with Termpaint 0.3.0-3 and Qt 6. The installed binary linked Termpaint
without QtGui. This verifies the PTY boundary only.
