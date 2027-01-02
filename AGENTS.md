# MatterLeast agent bootstrap

This file is the entry point for automated coding agents working in this repository.

## Before changing code

1. Read [docs/README.md](docs/README.md).
2. From that index, open only the subsystem landing page relevant to the task.
3. Load only the detailed documents required for the code or invariant being changed.
4. Do not preload the whole `docs/` tree. The documentation is intentionally structured for progressive disclosure.

## Engineering rules

- Preserve existing architectural ownership and invariants unless the task explicitly changes them.
- Prefer model/source-layer solutions over UI-only workarounds when the behavior belongs to presentation or data flow.
- Treat `AbstractPostSource::layoutChanged` as a last-resort structural signal. It is allowed only for a real semantic identity-to-index remap that cannot be expressed as exact insert/remove/availability/replacement events. Never use it for content updates, pending/delivery state, ordinary geometry changes, append/remove, or optimistic confirmation. Read the structural-signal rules in `docs/post-sources/interface-and-indexing.md` before adding a new producer.
- When a change introduces a non-obvious invariant, ownership rule, restart/failure semantic, CI/platform trap, or deliberate limitation, update the appropriate documentation in the same PR.
- Keep public headers minimal; implementation-only helpers belong in private implementation where practical.
- Qt JSON iterator/index access may return non-owning `QJsonValueRef` or `QJsonValueConstRef` proxies, depending on Qt version and constness. Never capture such a proxy in a deferred callback or retain it across container destruction/mutation. Materialize an explicit `QJsonValue` (or the needed owning scalar/object) before capture; `const auto` does not guarantee ownership. Exercise the asynchronous completion path in regression tests.
- All test and example data must be synthetic and abstract, with no connection to real people, organizations, brands, deployments, or other real-world data. This applies to unit and integration tests, fixtures, mocks, sample payloads, screenshots, documentation examples, and regression reproductions. Use generic names (e.g. `User A`, `Team A`, `Channel A`), reserved example domains, and deliberately fabricated identifiers, messages, timestamps, and derived values. Preserve only the structure and semantics needed to reproduce the behavior; never reuse real data, even if it is public, seemingly harmless, partially anonymized, or hashed. Real protocol and product names are appropriate only when technically necessary to identify the actual integration or dependency, not as incidental fixture data.
- Never include deployment-specific organization names, hostnames, account or user identities, channel/post/team IDs, credentials, message contents, or values derived from real deployments in any repository content, fixtures, screenshots, logs, generated artifacts, commit messages, branch names, PR descriptions or issue comments. Use invented identities, reserved example domains or `.invalid`, and synthetic IDs and hashes. Never copy production logs verbatim; extract only generic behavior and reconstruct a synthetic reproduction. Check added lines and commit metadata before publishing. Runtime server-aware behavior must derive origins and instance-specific data from configured Mattermost accounts, not repository constants.
- Working feature/bugfix branches and open PRs may contain as many development commits as useful. PR commit count is not a cleanup target: do not squash, rebase, rewrite, or force-push a branch merely to make the PR contain one commit.
- Put `[skip ci]` in intermediate commit messages when that commit is not intended to be built/tested on its own. Leave it out of commits whose resulting branch state should run CI.
- Merge ordinary code changes to `master` with GitHub squash merge. The requirement for one meaningful commit applies only to the resulting squash-merge commit on `master`, not to the commits inside the PR branch. Its title/body must describe the implemented behavior, not merely the issue number or a generic "fix".
- Do not merge code changes until required CI is green for the code state being merged.

## Frontend UI quality

- Match neighboring production UI and platform conventions: consistent baselines, margins, icon sizes, palette roles and touch targets. Use existing theme-aware SVG actions.
- Prefer concise labels, semantic grouping, predictable Back/Cancel and fixed primary actions outside scrollable forms. Check narrow screens, long translations/data, light/dark themes, IME, focus and busy/error states; avoid overlapping or unreachable controls.
- Every visible action must operate on its exact account/team/channel target, preserve unsaved input on rejection, avoid duplicate submission and give useful feedback. Do not count stubs as parity.
- Reuse shared command/model state. Extend existing tests with meaningful geometry, visibility and scope assertions. Distinguish automated tests from physical-device or screenshot verification.

## Symbolic icons and themes

- Never display a monochrome SVG directly via a raw `QIcon(":/icons/...")` and assume Qt will recolor it. The SVG is an alpha mask, not the final color. Reuse the existing palette-aware rendering path; do not create parallel tint helpers or hardcode black/white.
- Desktop icon-only buttons: use `ThemeIconButton` with `ThemeIconResourceProperty` and an appropriate icon size, tooltip and accessible name. Menu actions: use `IconUtils::setMenuActionIcon` and the existing palette refresh path. Elsewhere use `IconUtils::tintedSymbolicIcon` with the appropriate live palette role and update on palette/style changes; `IconUtils::symbolicIcon` is only a palette snapshot.
- Sidebar virtual destinations: extend `ChannelItemDelegate`'s symbolic icon mapping and its existing cache so icons use the current `Text` or selected `HighlightedText` color at paint time. Do not merely set a raw DecorationRole icon on the tree node and forget its delegate. Preserve the icon's alpha and normal/selected contrast, including during live theme switching.
- Quick: use `icon.color` bound to the corresponding MobileTheme foreground (including disabled state), or the existing `image://sidebar-icons/` provider with a live theme color for sidebar rows. Do not use an untinted Image for symbolic controls. Leave full-color avatars, emoji and application artwork alone.
- Before submitting an icon change, inspect a neighboring implementation and verify light, dark, selected and disabled states as applicable, plus live palette changes. Add regression coverage for newly introduced rendering paths; preserve SVG rasterization via existing helpers so minimal Qt installations without the SVG image plugin remain supported.

## Shared long-list sources

Keep these six MIT-licensed files byte-for-byte identical under `Ri0n/matterleast:sources/` and `psi-im/psi:src/`. This includes comments, license notices and line endings.

- `long-list/LongListCore.h`, `long-list/LongListCore.cpp`, `long-list/ScrollMomentum.h`
- `widgets/LongListWidget.h`, `widgets/LongListWidget.cpp`, `widgets/LongListWidgetLayout.cpp`

Before editing or removing an API, inspect both current branches, application callers, tests and optional benchmarks. Local reachability alone cannot establish that shared code is unused. Psi uses viewport residency, center anchoring, cached row estimates and hover surface colors. MatterLeast uses stable-neighbor remapping, message stepping, a leading spacer and row-specific hover bounds. Keep product policy in the consuming widgets.

Reconcile changes in both directions and prepare paired PRs. Run both projects' long-list tests and affected chat regressions. Verify all six file pairs on the proposed revisions with `cmp` or Git blob IDs. Report any missing checkout, mismatch or untested path before claiming synchronization.

## Refactoring and code-size discipline

- Trace changed APIs to production consumers across supported configurations, including Qt/QML dispatch and external ABI. A test-only finding requires review. Search integration fixtures, optional benchmarks and workflow-generated targets too. Compare the old and new assertions against concrete regressions before deleting an API. Preserve failure paths, identity isolation, negative checks, timing determinism and resource/request limits. Move fixture setup into tests and remove checks for retired behavior only after checking the active path.
- Keep narrow probes or controls when they materially improve test precision or determinism. Place `// @test-support <reason>` immediately above the declaration, explaining the invariant or failure it detects. Prefer read-only probes. Keep test and release behavior identical. A marker documents one symbol and never exempts its dependencies. Review stale markers against all configurations and remove redundant ones when production starts using the API.
- Prefer removing complexity to adding abstractions. Introduce a shared class only when it eliminates actual duplicated behavior or enforces a necessary invariant; reuse existing owners and models first. Do not unify frontend-specific rendering or split files merely to reduce a class's apparent size.
- In the same change, remove replaced implementations, obsolete adapters, unused methods/fields/includes and dead tests. Do not keep compatibility wrappers without a concrete supported consumer.
- Extend existing behavioral tests and fixtures first. Cover meaningful regressions, ownership and failure paths; do not create a separate heavyweight fixture or test for every trivial change, getter or forwarding method. Delete redundant tests when their behavior is covered elsewhere. Keep smoke-test implementation outside production entry points and release targets where practical.
- For pure refactoring, aim for a net reduction in production code; explain any increase by concrete behavior or invariants. Report added/deleted lines separately for production C++, QML, tests and documentation, and distinguish new features from refactoring. Check actual diffs and removed call sites before declaring completion.
- Keep shared application logic independent of Widgets and QML. Frontend controllers should compose models and route navigation, not own duplicate domain policies. Preserve the authoritative Account/Backend ownership contract.
- Use GitHub Issues for work planning and outstanding tasks, and the pull request description for implementation progress, verification and explicit limitations. Do not append per-PR progress or CI checklists to Roadmap.md. Keep durable architectural decisions and invariants in the relevant subsystem documentation. Do not claim completion based on file moves, test count or green CI alone.

## Android frontend

- For Android/frontend work, read [docs/android-architecture-plan.md](docs/android-architecture-plan.md) and the linked detailed plan for the relevant work package before changing code. Record findings, current/target ownership, preserved invariants, plan changes and test results in those documents in the same PR. High-risk work requires its detailed plan before implementation.
- Android/refactor PRs now target `master` (#498 integrated the Android branch); preserve desktop visual behavior, Qt5/Qt6 and no QML dependency. Separate frontend implementations rather than #ifdef inside Widgets classes. Shared long-list engine is QtCore and generic.
- Follow [cross-project licensing plan](docs/android/licensing.md); all new independently authored mobile QML UI and its supporting C++/Quick components must use standard MIT (GPL-2.0 compatible) for future Psi reuse; preserve copyright and full license notices when copying; never infer relicensing authority from commit author or overwrite third-party notices.

## Remote release control

MatterLeast releases can be created or retargeted without a local checkout through `.github/workflows/release-control.yml`.

- For a normal release request, after explicit authorization verify current master CI and create `release/vX.Y.Z` (for example `release/v1.6`) at that exact SHA. `.github/workflows/release.yml` handles branch creation, builds the full package matrix with the requested version, creates the immutable tag after asset verification, publishes the release, and promotes the signed stable update pointer. Never retarget the release branch or move the tag in this normal flow. After successful stable promotion the workflow deletes the temporary release request branch only if its ref still names the original tagged commit and the commit remains in master history. Leave failed requests intact; see [Maintainer workflow](docs/maintainer-workflow.md).
- The legacy owner-only command issue remains available for exceptional operations: exact title `[matterleast release]` and JSON body such as `{"tag":"v1.6","target":"master","move_existing":false,"run_release":true}`. Moving a published tag requires separate explicit approval. Verify the assets and stable update pointer before reporting release completion.
- To move an existing release tag, set `move_existing` to `true` and point `target` at the desired branch, tag, or commit SHA.
- To update only the tag without starting a release build, set `run_release` to `false`.
- The issue-trigger path is intentionally restricted to commands created by the repository owner. Do not weaken that guard.
- `release-control.yml` explicitly dispatches `.github/workflows/release.yml` after creating or moving the tag. Do not rely on the tag push itself to trigger the release because pushes performed with `GITHUB_TOKEN` do not start another push-triggered workflow.
- Release-control requests are serialized with workflow concurrency; do not remove that serialization without replacing it with equivalent protection against concurrent tag mutation.
- The workflow also supports manual `workflow_dispatch` with the same tag/target/move/run-release semantics.

## Documentation routing

The authoritative documentation index is [docs/README.md](docs/README.md). Top-level files in `docs/` are landing pages; detailed subsystem contracts live in focused subdirectories. Historical/obsolete architecture belongs under `docs/deprecated/`.
