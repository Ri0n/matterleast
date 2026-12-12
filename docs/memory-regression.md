# Desktop memory regression analysis

Run **Memory Regression Analysis** manually after the workflow exists on the
default branch. The default comparison uses v2.7, v3.0 and v3.1. Supply two
revisions (leave intermediate empty) to narrow a regression. Use startup_only
for a faster comparison without building QtTest targets. Builds use the
same Qt, compiler, flags, and machine. No release targets or ordinary CI jobs
are added. The dedicated comparison also runs when its own workflow, runner
or runner tests change in a pull request, to validate the benchmark itself. The workflow records resolved commit IDs, toolchain and raw samples.

For existing Linux build directories, use:

```sh
xvfb-run -a python3 scripts/memory-regression.py \
  --build baseline /path/to/baseline/build \
  --build candidate /path/to/candidate/build --output /tmp/ml-memory
```

The script launches a fresh isolated profile for each repetition; five
repetitions alternate revisions. The desktop binary is measured without
accounts, after a visible X11 window appears and a fixed settling interval.
The other scenarios are selected existing QtTest functions running offscreen
in separate processes: login retry, navigation restoration, thread
replacement/opening, virtual list materialization, emoji cache. They are
diagnostic proxies, not logged-in desktop measurements. Compare the source
and fixtures of the selected tests at both revisions before attributing a
difference to production code; identical names do not guarantee identical
workloads. A failed workload fails the comparison. Short successful tests
can have insufficient samples; their kernel peak RSS is still available.

The report separates steady startup median, sampled peaks, and kernel peak
RSS from per-child wait4 (Linux ru_maxrss in KiB). The latter captures short
tests even when polling misses them, but includes startup/teardown and
cannot recover peak PSS. A sampled peak needs at least three observations;
if any repetition lacks coverage, report n/a with the valid run count, not
a median of only the longer runs. Ranges show run-to-run variability and
are not confidence intervals. The report also measures time to the first
observed visible window, not time to login readiness.
RSS includes shared pages; PSS apportions shared pages, private is clean plus
dirty private memory, and SwapPss is reported separately. Sampling misses
short-lived peaks; test process teardown and fixture overhead affect peaks.

For locally built or packaged standalone native desktop executables, run:

```sh
xvfb-run -a python3 scripts/memory-regression.py \
  --binary old /path/to/old/matterleast \
  --binary new /path/to/new/matterleast --output /tmp/ml-binaries
```

This mode compares startup only. Use direct binaries, not launch scripts
or wrappers that start another process. Keep runtime libraries and
environment comparable. The metadata records binary SHA-256, file size,
build type from CMakeCache.txt when available, and run parameters.
Standalone binary build type is unknown; file size and debug symbols
alone cannot establish optimization settings. Compare like with like.
No threshold is enforced. Inspect raw time series and repeat suspicious
results. Optional heaptrack runs on selected navigation tests separately,
so profiler overhead cannot contaminate normal measurements. The compressed
profiles can be opened in heaptrack_gui; compare temporary allocations,
peak consumers and retained allocations by call stack, not only totals.
Profiled test exit does not measure retained memory at intermediate stages.

Optional future work, only if a real-session regression warrants it:
a revision-independent synthetic server and desktop UI
driver with verified synchronization barriers for login, controlled history
sizes, sequential channel switching, closing tabs and reconnect cycles.
Do not claim those end-to-end phases or an automated bisect are covered by
the current proxy tests. Android is outside this Linux desktop benchmark.
