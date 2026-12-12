#!/usr/bin/env python3
"""Compare Linux desktop startup and selected QtTest workloads across builds."""
import argparse
import hashlib
import json
import os
import platform
import signal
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


def reap(process, block=False):
    """Reap exactly this child and retain its own kernel high-water RSS."""
    pid, status, usage = os.wait4(process.pid, 0 if block else os.WNOHANG)
    if pid == 0:
        return None
    # Popen must not attempt a second wait; wait4 already consumed the status.
    process.returncode = os.waitstatus_to_exitcode(status)
    return usage.ru_maxrss


def stop_and_reap(process):
    if process.returncode is not None:
        return None
    # Do not use Popen.terminate/poll/wait: they can consume wait4's status.
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.kill(process.pid, sig)
        except ProcessLookupError:
            pass
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            peak = reap(process)
            if peak is not None:
                return peak
            time.sleep(0.02)
    return reap(process, block=True)


def sampled_peak(samples):
    # A single startup/teardown sample is not a credible workload estimate.
    if len(samples) < 3:
        return None
    return {key: max(s[key] for s in samples) for key in METRICS}


def measure(command, log, startup, interval, timeout, settle, hold):
    with tempfile.TemporaryDirectory(prefix="ml-memory-") as directory, log.open("wb") as output:
        env = isolated_env(Path(directory), "xcb" if startup else "offscreen")
        begin = time.monotonic()
        process = subprocess.Popen(command, env=env, stdout=output, stderr=subprocess.STDOUT)
        samples = []
        ready = None
        last_window_check = -1.0
        peak_rss = None
        try:
            while True:
                elapsed = time.monotonic() - begin
                if elapsed > timeout:
                    raise RuntimeError(f"workload timeout: {log.name}")
                peak_rss = reap(process)
                if peak_rss is not None:
                    if startup or process.returncode != 0:
                        raise RuntimeError(f"unexpected exit {process.returncode}: {log.name}")
                    break
                sample = read_memory(process.pid)
                if sample is not None:
                    samples.append(dict(seconds=round(elapsed, 4), **sample))
                if startup:
                    if ready is None and elapsed - last_window_check >= 0.2:
                        last_window_check = elapsed
                        if visible_window(process.pid, env):
                            ready = time.monotonic() - begin
                    if ready is not None and elapsed >= ready + settle + hold:
                        break
                time.sleep(interval)
        finally:
            if process.returncode is None:
                peak_rss = stop_and_reap(process)
        if not startup:
            # QtTest may return zero even if the selected workload was skipped.
            output.flush()
            result_text = log.read_text(errors="replace")
            if not re.search(r"(?m)^PASS\s*:\s*[^\n]*::" +
                             re.escape(command[-1]) + r"\(", result_text):
                raise RuntimeError(f"selected QtTest workload did not pass: {log.name}")
        if peak_rss is None or peak_rss <= 0:
            raise RuntimeError(f"no kernel peak RSS: {log.name}")
        result = dict(samples=samples, elapsed_seconds=round(time.monotonic() - begin, 4),
                      sample_count=len(samples), kernel_peak_rss=peak_rss,
                      sampled_peak=sampled_peak(samples))
        if startup:
            stable = [s for s in samples if s["seconds"] >= ready + settle]
            if len(stable) < 2:
                raise RuntimeError(f"insufficient steady-state samples: {log.name}")
            result["steady"] = median_samples(stable)
            result["first_visible_seconds"] = round(ready, 4)
        return result


def summarize(runs):
    groups = ("sampled_peak", "steady") if "steady" in runs[0] else ("sampled_peak",)
    result = {}
    for group in groups:
        for key in METRICS:
            values = [r[group][key] for r in runs if r[group] is not None]
            # Do not silently exclude runs with poor coverage from a median.
            result.setdefault(group, {})[key] = distribution(values, len(runs))
    result["kernel_peak"] = {"rss": distribution(
        [r["kernel_peak_rss"] for r in runs], len(runs))}
    if "first_visible_seconds" in runs[0]:
        result["startup_time"] = {"seconds": distribution(
            [r["first_visible_seconds"] for r in runs], len(runs))}
    return result


def distribution(values, total):
    return dict(median=statistics.median(values) if len(values) == total else None,
                minimum=min(values) if values else None,
                maximum=max(values) if values else None,
                valid=len(values), total=total)


def report(results):
    baseline = next(iter(results))
    lines = ["# Desktop memory comparison", "",
             "Median and observed range of independent runs; delta relative to " + baseline + ".",
             "QtTest workloads are diagnostic proxies, not live client phases.",
             "Kernel peak RSS includes process startup/teardown; sampled peaks are lower bounds.",
             "Sampled peaks require at least three samples in every run; otherwise the median is n/a.",
             "Startup time is seconds to first observed visible window, not login readiness.", "",
             "| Workload | Statistic | Metric | Revision | Median | Min–max | Runs | Delta |",
             "|---|---|---|---|---:|---:|---:|---:|"]
    for case, base in results[baseline].items():
        for group, metrics in base.items():
            for metric, reference in metrics.items():
                scale = 1 if metric == "seconds" else 1024
                unit = "s" if metric == "seconds" else "MiB"
                for label, cases in results.items():
                    entry = cases[case][group][metric]
                    value = entry["median"]
                    ref = reference["median"]
                    delta = f"{(value/ref-1)*100:+.1f}%" if ref and value is not None else "n/a"
                    middle = f"{value/scale:.2f} {unit}" if value is not None else "n/a"
                    span = (f"{entry['minimum']/scale:.2f}–{entry['maximum']/scale:.2f}"
                            if entry["minimum"] is not None else "n/a")
                    lines.append(f"| {case} | {group} | {metric} | {label} | "
                                 f"{middle} | {span} | {entry['valid']}/{entry['total']} | {delta} |")
    return "\n".join(lines) + "\n"


def binary_metadata(path, build=None):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    result = dict(filename=path.name, sha256=digest.hexdigest(), size_bytes=path.stat().st_size,
                  build_type="unknown")
    if build is not None:
        cache = build / "CMakeCache.txt"
        if cache.is_file():
            for line in cache.read_text().splitlines():
                if line.startswith("CMAKE_BUILD_TYPE:STRING="):
                    result["build_type"] = line.partition("=")[2] or "unknown"
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sources = parser.add_mutually_exclusive_group(required=True)
    sources.add_argument("--build", nargs=2, action="append",
                         metavar=("REVISION", "BUILD_DIR"))
    sources.add_argument("--binary", nargs=2, action="append",
                         metavar=("LABEL", "EXECUTABLE"),
                         help="Compare standalone desktop binaries; startup only")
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
    entries = args.build or args.binary
    builds = {label: Path(path).resolve() for label, path in entries}
    if len(builds) != len(entries) or len(builds) < 2:
        parser.error("provide at least two distinctly labelled builds or binaries")
    selected = list(dict.fromkeys(args.case or (["startup"] if args.binary else CASES)))
    if args.binary and selected != ["startup"]:
        parser.error("--binary supports only the startup workload")
    args.output.mkdir(parents=True, exist_ok=True)
    def executable_for(label, case):
        return builds[label] if args.binary else builds[label] / CASES[case][0]

    metadata = {"platform": platform.system(), "kernel": platform.release(),
                "machine": platform.machine(), "repeat": args.repeat,
                "interval": args.interval, "settle": args.settle, "hold": args.hold,
                "binaries": {}}
    for label in builds:
        metadata["binaries"][label] = {}
        for case in selected:
            executable = executable_for(label, case)
            if not executable.is_file() or not os.access(executable, os.X_OK):
                parser.error(f"missing executable for {label}/{case}: {executable}")
            metadata["binaries"][label][case] = binary_metadata(
                executable, builds[label] if args.build else None)
    (args.output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    raw = {label: {case: [] for case in selected} for label in builds}
    # Alternate revisions on each repetition to reduce ordering effects.
    for case in selected:
        for repeat in range(args.repeat):
            order = list(builds)
            order = order[repeat % len(order):] + order[:repeat % len(order)]
            for label in order:
                _, *selectors = CASES[case]
                index = list(builds).index(label)
                log = args.output / f"{case}-{index}-{repeat}.log"
                command = [str(executable_for(label, case)), *selectors]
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
