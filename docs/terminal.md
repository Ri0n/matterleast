# Linux terminal frontend

P01 provides the opt-in Qt 6 build, executable metadata and terminal transport probe.
Normal interactive startup reports that account access is pending. Neither executable
opens an account or reads settings. Future profile, token, layout, caches and outbox
storage must remain independent of Widgets, including during concurrent use.

Use a separate build directory and install Termpaint development files (target 0.3.0),
the Qt 6 headless runtime dependencies and LinguistTools.

```sh
cmake -S . -B build-tui -G Ninja -DMATTERLEAST_BUILD_TUI=ON -DBUILD_TESTING=ON
cmake --build build-tui
ctest --test-dir build-tui -L terminal --output-on-failure
```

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
