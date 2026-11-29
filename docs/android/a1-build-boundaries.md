# A1 — build boundaries and baseline
Status: planned; no implementation yet. [Roadmap](../android-architecture-plan.md).

## Existing and findings
Root CMake unconditionally finds Widgets, Network, Sql, WebSockets, Svg, adds plugins and QSourceHighlite; matterleast-core OBJECT recursively collects active cpp and links Widgets, spellcheck, Qite optionally. The ANDROID branch references obsolete root sources. Tests mix real production core and Widgets. CI push is master-only, PR trigger unfiltered. See [maintainer workflow](../maintainer-workflow.md), dependency lock and SDK packaging. Existing Qt5/Qt6 support, version/tag, SDK ABI and desktop packaging are constraints.

## Target / changes
- Produce a complete inventory of translation units (including headers, generated moc/uic, resources, feature gates), direct and transitive Qt dependencies, optional dependencies, app singleton access and platform calls. Record actual file-to-target allocation, unknowns, baseline CI and desktop performance/visual fixtures here or a focused linked document BEFORE each extraction.
- Make a true QtCore/Network/Sql/WebSockets application target; QtGui support is separate and optional, no Widgets/Qml/Quick in reusable headless presentation. Widgets frontend target keeps Qite, syntax highlighting, text editors, graphical adapters. Explicit source membership or narrowly scoped checked lists, not catch-all glob. Preserve native platform adapters and Qt5/Qt6 feature gates.
- Incremental extraction: first tests of already independent classes, then move compile units as dependencies removed; temporary compatibility target must have named removal milestone. Do not pretend current mixed core is headless by renaming it. Guard target closure and source includes; check runtime linked modules and run real QCoreApplication without display. Android stale branch must fail clearly until B1.
- Ensure both PR and integration-branch CI, no integration release publishing. Existing desktop packaging, no QML discovery/dependency; exercise core-only config in environment without GUI dev packages where possible. Record actual test results, not presumed success.
## Preserve / avoid
No application behavior or layout change, no new feature/Qt upgrade, no packaging/SDK rename. Do not add Android QML in A. See licensing plan before splitting old files.
## PR sequence and exit
A1.1 baseline/inventory + test architecture; A1.2 split target ownership with current build working; A1.3 gate subset and extend after A2–A8. Final closure proven A9. Baseline and each subsequent change recorded in this document before implementation. All pending.
