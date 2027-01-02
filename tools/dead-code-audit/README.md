# C++ and Qt reachability audit

Run from the checkout root with Python 3.10+ and matching libclang and
clang.cindex bindings. On Ubuntu 24.04 use clang, python3-clang, cppcheck and
/usr/bin/python3. The manual [workflow](../../.github/workflows/dead-code-audit.yml)
builds Linux Qt 6 Widgets and tests with multimedia and AI off. It needs only
read access. For a local run, use an out-of-source Ninja build with
CMAKE_EXPORT_COMPILE_COMMANDS=ON and BUILD_TESTING=ON, then build it first
to generate headers, moc includes and configuration files.

```sh
python3 tools/dead-code-audit/test_audit.py
python3 tools/dead-code-audit/audit.py build/compile_commands.json --output audit
cppcheck --project=audit/production.json --library=qt --enable=unusedFunction --quiet -j1 --xml --xml-version=2 2>audit/cppcheck.xml
```

Read summary.txt, then inspect report.json for caller IDs, cycles, file and line,
approximate definition span, other textual mentions, roots and errors.
The two entries in units and roots are production followed by tests.
Nonzero exit on failed translation units or empty production keeps partial
results for diagnosis. A successful parse only covers the selected commands.
Keep production.json local as it can include build flags and local paths.
Cppcheck uses project include directories and its Qt model to avoid parsing SDK
headers. Check its diagnostics before using unusedFunction as supporting evidence.

## Deliberate test support

Place a standalone comment immediately above a function declaration or inline
definition. Give a concrete reason and mark just one overload per line.

```cpp
// @test-support Measure retained bytes without depending on allocator noise.
long retainedBytes() const;
```

The audit binds the declaration to its Clang USR and computes reachability
before it examines the marker. A tested symbol outside production reachability
moves from `candidates` to `test_support` with status `test-support`, its reason,
source location and caller evidence. It never becomes a root. Dependencies and
other overloads keep their own classifications.

Review `test_support_issues` in JSON or the text summary. A missing test path
leaves the symbol in `unreached`. Production reachability makes the annotation
redundant. Empty reasons, duplicate markers, ambiguous or unbound declarations
and missing definitions need review too. Only parsed production files are
checked. A missing test target or a failed parse can produce a stale finding.
Verify the build configuration before removing a probe.

## Interpretation

- Each run treats one compilation database as one configuration. Use separate
  directories for Qt 5, Qt 6, Quick/Android, platform toolchains and feature
  flags. Run on the build host with the right sysroot. Compare findings across
  runs and inspect excluded files before acting. Other platforms are not
  exercised by the desktop workflow.
- Source or output paths under test, tests or testing select the test graph.
  Put tests in those directories. Test functions are conservative roots.
  A test-only finding has a path from tests through either graph and no path
  from production roots through production edges. Unreached means neither path
  was found. Production callers may themselves be unreachable. Cycles are
  strongly connected components among production candidates.
- Clang USRs distinguish overloads and unite declarations with definitions.
  The scan follows direct calls and references, including address-taking.
  For system-header emplace, emplace_back, emplace_front, emplace_hint and
  try_emplace calls it also follows instantiated helper calls back into project
  code. This requires definitions visible to libclang. The original caller
  retains the edge, so a test-only insertion stays on the test graph.
  The QPrivateSignal marker emitted by Q_OBJECT is excluded from the inventory.
  Entry points, virtual methods, destructors, global references, public paths
  and recognized slots/invokables are conservative roots. Names in Q_PROPERTY,
  SIGNAL/SLOT, simple strings, UI files and QML/JS can protect all overloads.
  Generated build units and third_party are excluded. Plugin and QML class
  markers protect the class. Check factories and registration callbacks separately.
- Adjust --public with a project-relative regular expression for exported
  headers (default directories include, api and sdk). Use --exceptions keep.json
  with a JSON object mapping a report ID to a nonempty review reason.
  Exceptions root the symbol and its dependencies. Check unmatched_exceptions
  after renames. Avoid blanket exceptions for application code.
- Review templates, implicit calls, macro expansions, conditional compilation,
  plugin ABI, dynamically constructed strings and generated dispatch by hand.
  Asset hints cover QML stems and literal qrc aliases only. Entry documents,
  implicit module loading, translated resources and dynamic paths can look unused.
  LOC spans overlap and must not be summed as a deletion estimate.

Check candidate chains against the full source and product behavior. Linker
section removal and runtime coverage only describe a particular build or run.
Neither proves that a rare path is obsolete. Keep cleanup batches reviewable,
retain behavioral coverage and establish a baseline only after review.
