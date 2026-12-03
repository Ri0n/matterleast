# Cross-project source reuse and licensing
Status: MIT policy approved for original mobile UI code (2026-12-03); historical source relicensing still requires provenance review. [Roadmap](../android-architecture-plan.md).

## Findings
MatterLeast root COPYING contains GPLv3, COPYING.LESSER supplies LGPL terms; individual legacy files such as ChannelTree.cpp and OutgoingPostCreator.cpp explicitly credit Lyubomir Filipov and LGPL-3.0-or-later. Psi COPYING contains GPLv2 plus linking exceptions; individual files must be checked, not assumed uniform. LongListWidget.h, LongListWidget.cpp and LongListWidgetLayout.cpp already have MIT licensing (header/SPDX and LongListWidget.LICENSE; sidecar names h/cpp). SidebarItem.h credits Sergei Ilinykh but currently states LGPL-3.0-or-later. This is not a full copyright audit.

## Policy
Use standard MIT (SPDX-License-Identifier: MIT, Expat text) for new original project-owned source files and existing files for which the maintainer demonstrably controls all relevant rights and authorizes the additional MIT grant. This permits copying reusable modules between MatterLeast, Psi and AnyKeep while retaining copyright and license notices; MIT is compatible with GPLv2 and GPLv3. References: https://www.gnu.org/licenses/license-list.html#Expat and https://www.gnu.org/licenses/gpl-faq.html#v2v3Compatibility. Keep project-level licenses intact, preserve existing third-party and contributor notices, and include MIT text with copied files/distributions. Existing grants remain valid; no retroactive revocation. Prefer isolated generic QtCore code with no project-specific dependencies (especially LongListCore) over copying whole application classes.

A GitHub account/commit author is an audit hint, not proof of sole copyright: squash/rebase, bots, co-authors, copied/derived code, employers and earlier versions can hide provenance. Moving old LGPL code into a new filename does not make it MIT. Do not relabel an extracted file merely because the new commit is by Ri0n. Where exclusive rights unclear, keep original license or get written permission from all relevant rights holders, or create an independently authored implementation without copying protected code. A new file containing others' licensed code keeps those terms. Do not change third-party vendored files, generated files, assets or plugin SDK license indiscriminately. No blanket repo relicensing.

## Mobile UI and future Psi reuse

The maintainer confirmed that all newly authored QML UI is to use standard MIT (Expat), so it can subsequently be copied into Psi under its GPL-2.0-compatible license regime. Apply the same policy to newly authored supporting Qt Quick/C++ components, including generic list adapters, and mobile UI build code. Keep reusable presentation independent of MatterLeast-specific account/protocol classes where practical. Every new original source must carry an MIT SPDX identifier and copyright notice; retain the canonical `LICENSES/MIT.txt` and include the complete license and copyright notices when transferring files to Psi. Do not introduce GPL-3.0-only or LGPL-3.0-only code into the reusable UI, nor change licensing of existing or third-party code without verified permission. Evaluate imported code and dependencies separately; the MIT grant on our own files does not relicense them.

## Audit work package L1 (before or alongside A1; separate review)
1. Enumerate current source files and license notices; inspect file history with rename/copy tracking, blame, original imports, co-author trailers and PRs; check underlying provenance, not only last modifier. Record per-file status: already MIT / eligible pending authorization / mixed or derived / uncertain. Keep evidence and explicit exceptions.
2. For eligible files obtain/record maintainer authorization to add MIT grant; preserve attribution and any other applicable notices. Add canonical MIT text and per-file SPDX/copyright (or full notice where portability needs it); copied modules must carry full notice. Decide whether to express an additional dual-license option where helpful, not automatically replace all historical headers.
3. Separate mechanical license-only PRs from behavioral changes, review diff and audit table. Future independently authored new files use MIT from creation under the approved policy; imported/derived files are exceptions documented in PR. Add lint/documentation if useful, not a false automated copyright determination.
4. Reusable extraction PRs list provenance and destination compatibility. If a module is shared across projects, preserve upstream source reference and tests; avoid inventing shared repository/submodule before demonstrated reuse.
Open: exact file-by-file ownership audit and actual additional grants not yet done. No root license change.

## L1 preliminary path-history evidence (2026-11-29)

GitHub commits API for the following current cpp paths, up to 100 results per path at integration baseline. All returned mapped commit authors are Ri0n; counts and co-author trailers below. This is NOT rename-following history or a rights determination. Headers, historical imports, employer rights, copied snippets and individual contributions still require review.

| Path | Commits | With co-author trailer | Status |
| --- | ---: | ---: | --- |
| backend/AccountIdentity.cpp | 1 | 0 | candidate, not cleared |
| migrations/NavigationSnapshotMigration.cpp | 1 | 0 | candidate, not cleared |
| workspaces/AccountListModel.cpp | 2 | 0 | candidate, not cleared |
| navigation/ViewNavigationSession.cpp | 6 | 1 | inspect co-author and provenance |
| workspaces/WorkspaceLayout.cpp | 5 | 0 | candidate, not cleared |
| workspaces/WorkspaceTreeModel.cpp | 5 | 0 | candidate, not cleared |
| widgets/LongListWidget.cpp | 16 | 1 | existing MIT notice; retain, audit extraction |
| widgets/LongListWidgetLayout.cpp | 2 | 0 | existing MIT notice; retain |

A1.1 does not modify licenses of these existing files. No grant inferred from the account. New original code should follow MIT policy; actual source relicensing will be a separate audited PR.
