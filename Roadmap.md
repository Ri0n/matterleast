# MatterLeast 3.1 integration

- [x] Merge #564 (classic smileys, desktop composer and rendering).
- [x] Merge #565 (first-run sign-in, consistent channel icons).
- [x] Merge #566 (thread root permalink).
- [ ] Verify combined CI and fix regressions.
- [ ] Finish Android composer classic smiley conversion and Backspace/IME behavior.
- [ ] Verify desktop composer draft reload, formatting/serialization and precise escaping; refresh existing rendered messages on option change.
- [ ] Add further user feedback fixes in this branch.
- [ ] Merge into master only after readiness and green CI; retry 3.1 release separately.

## Unified Unread sidebar

- [x] Desktop: replace Attention tab with priority group in Unread, independent of additional filters; deduplicate by account and destination. Preserve attention-only desktop tray count.
- [x] Shared model: non-interactive divider between unread and read when both groups exist. During desktop text filtering the separator is hidden.
- [x] Android: remove Attention selector, use shared divider, update history and smoke tests.
- [ ] Verify combined CI and device UI.
