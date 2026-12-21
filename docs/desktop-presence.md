# Desktop presence

Automatic activity is independent of the active conversation, View and manual status. `UserActivityMonitor` samples a single input/idle provider once per second and applies the existing per-connected-session `PresenceActivityPolicy`. While idle time is at most 60 seconds, it sends a nonmanual WebSocket activity heartbeat at most once per minute, immediately after activity resumes or the connection recovers. The server owns Away transitions and preserves manual status. The headless backend and Android need no desktop platform dependencies.

## Native idle sources

- Windows: GetLastInputInfo.
- Native X11: XScreenSaver; never use its XWayland counter as a whole-session reading.
- Wayland, including Qt XCB under a Wayland login: prefer the compositor's ext-idle-notify-v1 protocol. Version 2 requests input-only idle notifications; version 1 can also be affected by idle inhibitors. A short 1s watch estimates idle duration from threshold crossings for the existing presence policy. The first watch starts non-idle by protocol definition, so wait for the compositor acknowledgement and an observation interval rather than immediately claiming activity. An initial idle event is not enough to establish the previous duration.
- On GNOME/Phosh or if the Wayland protocol cannot provide a reading, try the session-bus Mutter IdleMonitor GetIdletime method asynchronously. Never turn a stale or failed response into an active reading.
- Otherwise fall back to actual input events observed by the application. No fabricated activity from open windows, focus, timers or network traffic.

`DesktopActivitySource` owns the provider via the monitor's callback; it is released when the monitor is detached. Wayland uses its own client connection, no Qt private Wayland interfaces, input-device binding, elevated privileges or input capture. It watches the compositor's first advertised seat (normal multi-monitor desktops share a seat); independent multi-seat sessions and legacy KDE-only idle protocols are not handled. Dispatch is nonblocking and sampled through the existing timer; compositor sync acknowledgement bounds the validity of cached activity. Failed connections and missing APIs retry with backoff. DBus calls have a bounded timeout. The protocol binding is generated offline from locally retained wire declarations so older Qt5 distributions do not need recent wayland-protocols XML packages.

The optional desktop-only Wayland build dependency is libwayland-client plus wayland-scanner; Qt DBus enables the Mutter fallback. CI and official Linux packages install the development dependency, including PPA and AppImage builds. No dependency is introduced into headless or Android targets.

CMake warns when the optional XScreenSaver or Wayland protocol dependencies are missing. Runtime diagnostics report the Qt platform/session on Linux and each observed native idle source or local Qt-input fallback at most once per attached provider. Wayland can initially report local fallback while waiting for compositor evidence; a subsequent native-source message confirms that global idle readings became available. These diagnostics do not change the provider selection, retry behavior or presence policy.

## DM presence after suspend

The desktop monitor compares wall-clock timestamps between timer ticks. A gap of at least 15 seconds (including a suspended or stalled event loop) triggers a WebSocket probe for each still-connected account. The gap is independent of input idle time and never counts as evidence of activity. A forward wall-clock adjustment can also trigger a probe.

Only a matching successful ping reply requests the batched status snapshot for known DM peers. Ordinary pings do not poll statuses. A disconnect discards the pending probe and leaves the normal reconnect recovery in charge. A newer status event takes precedence over the snapshot through the existing per-user revision check.

## Verification

The existing presence policy test exercises initial unknown state, an initially idle seat, compositor activity without application input, idle threshold, resumption and watch replacement. It does not emulate a compositor or DBus server. Physical acceptance: keep MatterLeast connected on one monitor, work in another application on the other monitor for several minutes, then stop all input long enough for the server's Away interval, resume, and repeat with a manually selected status. Test both native Wayland and XWayland, KWin/wlroots and GNOME where available. Confirm that minimizing MatterLeast does not stop global observations.
