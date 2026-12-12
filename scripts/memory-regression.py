#!/usr/bin/env python3
"""Compare Linux desktop startup and selected QtTest workloads across builds."""
import argparse
import json
import os
import re
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

CASES = {
    "startup": ("matterleast",),
    "login-retry": ("tests/login-bootstrap-test",
                    "doesNotEnterMainWindowWithEmptyProfileAndRecoversOnRetry"),
    "restore-tabs": ("tests/thread-tabs-integration-test",
                     "startupOnlyMaterializesSelectedTabAndVisibleDock"),
    "replace-thread": ("tests/thread-tabs-integration-test",
                       "replacingDockDisposesOldThreadView"),
    "open-threads": ("tests/thread-tabs-integration-test",
                     "coldThreadsOpenInSuccessiveTabs"),
    "virtual-list": ("tests/long-list-widget-test",
                     "materializationIsBoundedWithoutPlaceholderRows"),
    "emoji-cache": ("tests/message-formatter-test",
                    "runtimeCustomEmojiMetadataCacheIsBounded"),
}
METRICS = ("rss", "pss", "private", "swap_pss")


def read_memory(pid):
    """Read KiB, keeping proportional and private memory distinct."""
    values = {}
    try:
        for line in Path(f"/proc/{pid}/smaps_rollup").read_text().splitlines():
            key, _, value = line.partition(":")
            if key in ("Rss", "Pss", "Private_Clean", "Private_Dirty", "SwapPss"):
                values[key] = int(value.split()[0])
    except (FileNotFoundError, ProcessLookupError):
        return None
    if not all(k in values for k in ("Rss", "Pss", "Private_Clean", "Private_Dirty")):
        return None
    return dict(rss=values["Rss"], pss=values["Pss"],
                private=values["Private_Clean"] + values["Private_Dirty"],
                swap_pss=values.get("SwapPss", 0))


def isolated_env(root, platform):
    env = os.environ.copy()
    for key, name in (("HOME", "home"), ("XDG_CONFIG_HOME", "config"),
                      ("XDG_DATA_HOME", "data"), ("XDG_CACHE_HOME", "cache"),
                      ("XDG_STATE_HOME", "state"), ("XDG_RUNTIME_DIR", "runtime"),
                      ("TMPDIR", "tmp")):
        path = root / name
        path.mkdir(mode=0o700)
        env[key] = str(path)
    env.update(QT_QPA_PLATFORM=platform, QT_SCALE_FACTOR="1",
               QT_STYLE_OVERRIDE="Fusion", LC_ALL="C.UTF-8")
    # Avoid a session bus/keyring belonging to the operator's actual profile.
    env.pop("DBUS_SESSION_BUS_ADDRESS", None)
    return env


def visible_window(pid, env):
    return subprocess.run(
        ["xdotool", "search", "--onlyvisible", "--pid", str(pid)],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        timeout=3, check=False).returncode == 0


def median_samples(samples):
    return {key: statistics.median(s[key] for s in samples) for key in METRICS}


def measure(command, log, startup, interval, timeout, settle, hold):
    with tempfile.TemporaryDirectory(prefix="ml-memory-") as directory, log.open("wb") as output:
        env = isolated_env(Path(directory), "xcb" if startup else "offscreen")
        process = subprocess.Popen(command, env=env, stdout=output, stderr=subprocess.STDOUT)
        begin = time.monotonic()
        samples = []
        ready = None
        last_window_check = -1.0
        try:
            while True:
                elapsed = time.monotonic() - begin
                if elapsed > timeout:
                    raise RuntimeError(f"workload timeout: {log.name}")
                sample = read_memory(process.pid)
                if sample is not None:
                    samples.append(dict(seconds=round(elapsed, 4), **sample))
                code = process.poll()
                if code is not None:
                    if startup or code != 0:
                        raise RuntimeError(f"unexpected exit {code}: {log.name}")
                    break
                if startup:
                    if ready is None and elapsed - last_window_check >= 0.2:
                        last_window_check = elapsed
                        if visible_window(process.pid, env):
                            ready = time.monotonic() - begin
                    if ready is not None and elapsed >= ready + settle + hold:
                        break
                time.sleep(interval)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        if not startup:
            # QtTest may return zero even if the selected workload was skipped.
            output.flush()
            result_text = log.read_text(errors="replace")
            if not re.search(r"(?m)^PASS\s*:\s*[^\n]*::" +
                             re.escape(command[-1]) + r"\(", result_text):
                raise RuntimeError(f"selected QtTest workload did not pass: {log.name}")
        if not samples:
            raise RuntimeError(f"no memory samples: {log.name}")
        result = dict(samples=samples, elapsed_seconds=round(time.monotonic() - begin, 4),
                      sampled_peak={key: max(s[key] for s in samples) for key in METRICS})
        if startup:
            stable = [s for s in samples if s["seconds"] >= ready + settle]
            if len(stable) < 2:
                raise RuntimeError(f"insufficient steady-state samples: {log.name}")
            result["steady"] = median_samples(stable)
            result["first_visible_seconds"] = round(ready, 4)
        return result


def summarize(runs):
    groups = ("sampled_peak", "steady") if "steady" in runs[0] else ("sampled_peak",)
    return {group: {key: statistics.median(r[group][key] for r in runs)
                    for key in METRICS} for group in groups}


def report(results):
    baseline = next(iter(results))
    lines = ["# Desktop memory comparison", "",
             "Median of independent runs, MiB; delta relative to " + baseline + ".",
             "QtTest peak samples are diagnostic proxies, not live client phases.",
             "Sampled peaks are lower bounds; short-lived allocations may be missed.", "",
             "| Workload | Statistic | Metric | Revision | MiB | Delta |",
             "|---|---|---|---|---:|---:|"]
    for case, base in results[baseline].items():
        for group, metrics in base.items():
            for metric, reference in metrics.items():
                for label, cases in results.items():
                    value = cases[case][group][metric]
                    delta = f"{(value/reference-1)*100:+.1f}%" if reference else "n/a"
                    lines.append(f"| {case} | {group} | {metric} | {label} | "
                                 f"{value/1024:.2f} | {delta} |")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", nargs=2, action="append", required=True,
                        metavar=("REVISION", "BUILD_DIR"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeat", type=int, default=5)
    parser.add_argument("--interval", type=float, default=0.02)
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--settle", type=float, default=3)
    parser.add_argument("--hold", type=float, default=2)
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    if (args.repeat < 1 or not 0 < args.interval <= 1 or args.settle < 0
            or args.hold < 3 * args.interval or args.timeout <= args.settle + args.hold):
        parser.error("invalid repeat or timing parameters")
    builds = {label: Path(path).resolve() for label, path in args.build}
    if len(builds) != len(args.build) or len(builds) < 2:
        parser.error("provide at least two distinctly labelled builds")
    selected = args.case or list(CASES)
    args.output.mkdir(parents=True, exist_ok=True)
    raw = {label: {case: [] for case in selected} for label in builds}
    # Alternate revisions on each repetition to reduce ordering effects.
    for case in selected:
        for repeat in range(args.repeat):
            order = list(builds)
            order = order[repeat % len(order):] + order[:repeat % len(order)]
            for label in order:
                executable, *selectors = CASES[case]
                index = list(builds).index(label)
                log = args.output / f"{case}-{index}-{repeat}.log"
                command = [str(builds[label] / executable), *selectors]
                print(f"{case}: {label} ({repeat + 1}/{args.repeat})", flush=True)
                raw[label][case].append(measure(command, log, case == "startup",
                                                args.interval, args.timeout,
                                                args.settle, args.hold))
                (args.output / "samples.json").write_text(json.dumps(raw, indent=2) + "\n")
    summary = {label: {case: summarize(runs) for case, runs in cases.items()}
               for label, cases in raw.items()}
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    (args.output / "report.md").write_text(report(summary))


if __name__ == "__main__":
    main()
