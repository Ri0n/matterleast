"""Measure release, master and candidate under identical isolated Linux profiles."""

import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

ROLES = ("release", "master", "candidate")
SCENARIOS = ("stress", "large", "avatars", "idle", "scroll", "search")


def measure(binary, scenario, log, budget=0):
    with TemporaryDirectory() as home:
        runtime = Path(home) / "runtime"
        runtime.mkdir(mode=0o700)
        env = dict(os.environ, HOME=home, XDG_RUNTIME_DIR=str(runtime),
                   XDG_CONFIG_HOME=home + "/config", XDG_DATA_HOME=home + "/data",
                   XDG_CACHE_HOME=home + "/cache", QT_QPA_PLATFORM="offscreen",
                   QT_STYLE_OVERRIDE="Fusion", QT_SCALE_FACTOR="1", QT_FONT_DPI="96",
                   MALLOC_ARENA_MAX="2", TZ="UTC", CHAT_BUDGET=str(budget))
        with log.open("wb") as stream:
            subprocess.run([binary, scenario], env=env, stdout=stream,
                           stderr=subprocess.STDOUT, timeout=180, check=True)
    for line in reversed(log.read_text(errors="replace").splitlines()):
        if line.startswith("RESULT "):
            return json.loads(line[7:])
    raise ValueError("Missing measurement")


def comparison(samples):
    yield "| Metric | Release | Master | Candidate | Δ vs release | Δ vs master |"
    yield "|---|---:|---:|---:|---:|---:|"
    for key in sorted(set().union(*samples.values())):
        values = [samples.get(role, {}).get(key) for role in ROLES]
        cells = ["—" if v is None else f"{v:,.2f}" if isinstance(v, float)
                 else f"{v:,}" for v in values]
        for base in values[:2]:
            value = values[2]
            if value is None or base is None:
                cells.append("—")
            elif base > 0:
                cells.append(f"{(value - base) / base:+.1%}")
            else:
                cells.append(f"{value - base:+.2f} abs")
        yield "| " + " | ".join([key, *cells]) + " |"


def history_trials(root, output):
    # Only the two defaults use different production builds. Run all policy
    # overrides on the control binary, rotating the order to spread runner noise.
    budgets = {"master": 0, "50": 50, "80": 80, "100": 100, "candidate": 0, "viewport": -1}
    trials = {role: [] for role in budgets}
    order = list(budgets)
    for n in range(len(order)):
        for role in order[n:] + order[:n]:
            print("history", n, role, flush=True)
            binary = root / ("candidate" if role == "candidate" else "master")
            sample = measure(binary, "history", output / f"history-{n}-{role}.log", budgets[role])
            trials[role].append(sample)
            (output / "trials.json").write_text(json.dumps(trials, indent=2))
    failed = False
    for role, rows in trials.items():
        for master, sample in zip(trials["master"], rows):
            for key in ("history_requests", "thread_requests"):
                if sample[key] > master[key]:
                    print(f"::error::history {role} {key} increased vs master")
                    failed = True
    return {role: {key: median(row[key] for row in rows) for key in rows[0]}
            for role, rows in trials.items()}, failed


def main(root, output):
    output.mkdir(parents=True, exist_ok=True)
    lines = ["# Desktop performance", ""]
    revisions = output / "revisions.tsv"
    if revisions.exists():
        for line in revisions.read_text().splitlines():
            role, ref, sha = line.split("\t")
            lines.append(f"- {role} `{ref}` `{sha[:12]}`")
    lines += ["", "One fresh process per sample. Times and memory are informational.",
              "Scroll steps measure synchronous offscreen work. See the artifact for logs.", ""]
    failed = False
    results = {}
    scenarios = SCENARIOS
    if os.getenv("CHAT_TRIAL") == "1":
        results["history"], failed = history_trials(root, output)
        samples = results["history"]
        lines.extend(["## History (six runs per policy, medians)", "",
                      "New widgets are counted across all reversal steps. Peak rows are sampled after each step.",
                      "", "| Metric | " + " | ".join(samples) + " |", "|---|" + "---:|" * len(samples)])
        for key in sorted(samples["master"]):
            lines.append(f"| {key} | " + " | ".join(f"{row[key]:.2f}" for row in samples.values()) + " |")
        scenarios = ()
    for scenario in scenarios:
        samples = results[scenario] = {}
        lines.extend([f"## {scenario}", ""])
        for role in ROLES:
            print(scenario, role, flush=True)
            log = output / f"{scenario}-{role}.log"
            try:
                samples[role] = measure(root / role, scenario, log)
            except (ValueError, subprocess.SubprocessError, OSError) as exc:
                failed = True
                print(f"::error::{scenario} {role} failed ({exc})")
                lines.append(f"**Failed** {role} (see `{log.name}`)\n")
        # Ignore timer-driven background traffic for pass/fail. Compare
        # workload-specific endpoints against the same runner's master.
        if "master" in samples and "candidate" in samples:
            for metric in ("history_requests", "thread_requests"):
                if samples["candidate"][metric] > samples["master"][metric]:
                    failed = True
                    lines.append(f"**Regression** {metric} increased vs master.\n")
                    print(f"::error::{scenario} {metric} increased vs master")
        lines.extend(comparison(samples))
        lines.append("")
    (output / "samples.json").write_text(json.dumps(results, indent=2))
    report = "\n".join(lines)
    print(report)
    (output / "summary.md").write_text(report)
    if "GITHUB_STEP_SUMMARY" in os.environ:
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
            print(report, file=summary)
    return int(failed)


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]), Path(sys.argv[2])))
