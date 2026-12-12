# Desktop memory regression analysis

Run **Memory Regression Analysis** manually after the workflow exists on the
default branch. The default comparison uses v2.7, v3.0 and v3.1. Supply two
revisions (leave intermediate empty) to narrow a regression. Builds use the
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
workloads. A failed workload or missing sample fails the comparison.

The report separates steady startup median and median sampled peak.
RSS includes shared pages; PSS apportions shared pages, private is clean plus
dirty private memory, and SwapPss is reported separately. Sampling misses
short-lived peaks; test process teardown and fixture overhead affect peaks.
No threshold is enforced. Inspect raw time series and repeat suspicious
results. Optional heaptrack runs on selected navigation tests separately,
so profiler overhead cannot contaminate normal measurements. The compressed
profiles can be opened in heaptrack_gui; compare temporary allocations,
peak consumers and retained allocations by call stack, not only totals.
Profiled test exit does not measure retained memory at intermediate stages.

Remaining work: a revision-independent synthetic server and desktop UI
driver with verified synchronization barriers for login, controlled history
sizes, sequential channel switching, closing tabs and reconnect cycles.
Do not claim those end-to-end phases or an automated bisect are covered by
the current proxy tests. Android is outside this Linux desktop benchmark.
