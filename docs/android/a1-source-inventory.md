# A1 — initial source inventory

Baseline: master 0d07e15b29239dd0921d0e5d192f3c2b952e3279. Inventory from Git tree (active sources excluding deprecated/), not a transitive include audit. Current actual ownership is the mixed desktop OBJECT target except main.cpp, ai/McpStdioBridge.cpp, spellcheck, update/win helpers and feature/platform-excluded files; .mm handled separately. This inventory is a routing map, not a claim that an entire directory can compile headless.

| Directory | cpp | h | ui | mm | Intended audit route |
| --- | ---: | ---: | ---: | ---: | --- |
| (root) | 8 | 5 | 2 | 0 | A2/A5/A8 desktop shell/settings |
| ai | 4 | 3 | 0 | 0 | A8 optional |
| backend | 96 | 106 | 0 | 0 | A2/A3: mixed data/services, avatar/platform |
| channel-tree | 21 | 27 | 1 | 0 | A4 mixed |
| channel-tree-dialogs | 10 | 12 | 2 | 0 | A3/A7/A8 audit before extraction |
| chat-area | 64 | 65 | 12 | 0 | A5/A6/A7 mixed |
| choose-emoji-dialog | 2 | 3 | 1 | 0 | A3/A7/A8 audit before extraction |
| config | 1 | 1 | 0 | 0 | A2 config |
| crypto | 1 | 1 | 0 | 0 | A3 dependency audit |
| diagnostics | 0 | 1 | 0 | 0 | A3/A7/A8 audit before extraction |
| info-dialogs | 2 | 2 | 2 | 0 | A3/A7/A8 audit before extraction |
| integrations | 2 | 2 | 0 | 0 | A3/A7/A8 audit before extraction |
| login | 1 | 1 | 1 | 0 | A3/A7/A8 audit before extraction |
| migrations | 2 | 2 | 0 | 0 | A1 subset / A2 |
| navigation | 5 | 10 | 0 | 0 | A1 subset / A5 mixed |
| notifications | 2 | 5 | 0 | 0 | A8 policy/platform |
| options | 1 | 1 | 0 | 0 | A2 settings |
| plugins | 4 | 3 | 0 | 0 | A3 runtime/UI split |
| post-collection | 1 | 1 | 0 | 0 | A3/A7/A8 audit before extraction |
| preview-window | 1 | 1 | 1 | 0 | A3/A7/A8 audit before extraction |
| reactions | 1 | 2 | 0 | 0 | A3/A7/A8 audit before extraction |
| server-dialog | 1 | 1 | 0 | 0 | A3/A7/A8 audit before extraction |
| spellcheck | 4 | 1 | 0 | 1 | A7/A8 optional platform/editor |
| ui | 20 | 28 | 0 | 0 | A4/A8 widgets and policies |
| update | 5 | 5 | 0 | 0 | desktop only except independently useful policies |
| widgets | 3 | 2 | 0 | 0 | A6 engine extraction / desktop adapter |
| workspaces | 3 | 4 | 0 | 0 | A1 verified subset / A2 |

## Verified allocation for first PR
- `sources/backend/AccountIdentity.cpp` and corresponding header: matterleast-models (QtCore)
- `sources/migrations/NavigationSnapshotMigration.cpp` and corresponding header: matterleast-models (QtCore)
- `sources/navigation/ViewNavigationSession.cpp` and corresponding header: matterleast-models (QtCore)
- `sources/workspaces/AccountListModel.cpp` and corresponding header: matterleast-models (QtCore)
- `sources/workspaces/WorkspaceLayout.cpp` and corresponding header: matterleast-models (QtCore)
- `sources/workspaces/WorkspaceTreeModel.cpp` and corresponding header: matterleast-models (QtCore)
- Header-only support: navigation/NavigationTabsModel.h, workspaces/AccountConnectionState.h. Six existing model tests use same production library, no GUI application.
- All other files retain exact current CMake ownership; no path-based mass classification is applied. Full transitive header/link audit, generated moc/uic, resource and macro ownership, desktop Qt5/6 packaging dependency graph, and characterization of GUI performance remain open. Add actual dependency findings to relevant milestone before moving each group. No speculative split of mixed dirs.

## A1 progress

- [PR #428](https://github.com/Ri0n/matterleast/pull/428) accepted and squash-merged at `be913a656b219558d63c8a7e6770e768e8e96735`; all required CI completed successfully, including Qt5/Qt6 headless tests and desktop Windows. The six verified translation units are now linked from matterleast-models.
- [PR #429](https://github.com/Ri0n/matterleast/pull/429) proposes `cmake/MatterLeastDesktopSources.cmake` as explicit ownership of the remaining sources (247 ordinary mixed, 3 AI, 1 Windows update, 4 spellcheck cpp + 1 macOS mm, 4 entrypoints, plus the 6 already extracted models = 266 active translation units). Source coverage and old/new feature-gated selection tests are included; verification pending. This is not yet the final separation of business logic from Widgets.
