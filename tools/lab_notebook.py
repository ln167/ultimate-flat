#!/usr/bin/env python3
"""Performance Lab Notebook — view the evolution of algorithm variants.

Usage:
    python tools/lab_notebook.py                    # show all experiments
    python tools/lab_notebook.py --metric frame_ms  # filter by metric
    python tools/lab_notebook.py --diff A B         # compare two experiments by name

Each experiment is a JSON file in test_results/lab_notebook/ with:
  experiment: name of the approach (e.g., "baseline_serial", "parallel_6color")
  description: what changed (code/math/approach)
  config: parameters used
  metrics: measured results (take minimum across runs)
"""

import json, glob, sys, os
from pathlib import Path
from collections import defaultdict

LAB_DIR = "test_results/lab_notebook"


def load_all():
    """Load all experiment files, grouped by experiment name."""
    files = sorted(glob.glob(os.path.join(LAB_DIR, "*.json")))
    experiments = defaultdict(list)
    for f in files:
        try:
            with open(f) as fp:
                data = json.load(fp)
                data["_file"] = f
                experiments[data.get("experiment", "unknown")].append(data)
        except (json.JSONDecodeError, KeyError):
            pass
    return experiments


def best_run(runs):
    """For each metric, take the minimum value across runs (Casey's rule)."""
    best = {}
    for run in runs:
        for key, val in run.get("metrics", {}).items():
            if isinstance(val, (int, float)):
                if key not in best or val < best[key]:
                    best[key] = val
    return best


def show_all(metric_filter=None):
    """Show all experiments in chronological order with best metrics."""
    experiments = load_all()
    if not experiments:
        print(f"No experiments found in {LAB_DIR}/")
        return

    # Collect all metric names
    all_metrics = set()
    for name, runs in experiments.items():
        for run in runs:
            all_metrics.update(run.get("metrics", {}).keys())

    if metric_filter:
        all_metrics = {m for m in all_metrics if metric_filter.lower() in m.lower()}

    metric_names = sorted(all_metrics)

    # Sort experiments by earliest timestamp
    sorted_exps = sorted(experiments.items(),
                         key=lambda x: min(r.get("timestamp", "") for r in x[1]))

    # Print header
    print(f"{'Experiment':<30} {'Runs':>4} {'Description':<40} ", end="")
    for m in metric_names:
        print(f"{m:>15}", end=" ")
    print()
    print("-" * (75 + 16 * len(metric_names)))

    prev_best = None
    for name, runs in sorted_exps:
        best = best_run(runs)
        desc = runs[0].get("description", "")[:40]
        n = len(runs)

        print(f"{name:<30} {n:>4} {desc:<40} ", end="")
        for m in metric_names:
            val = best.get(m)
            if val is not None:
                # Show improvement vs previous experiment
                marker = ""
                if prev_best and m in prev_best and prev_best[m] > 0:
                    ratio = val / prev_best[m]
                    if ratio < 0.95:
                        marker = f" ({ratio:.2f}x)"
                    elif ratio > 1.05:
                        marker = f" ({ratio:.2f}x!)"
                print(f"{val:>15.4f}{marker}", end=" " * max(1, 16 - len(marker)))
            else:
                print(f"{'':>15}", end=" ")
        print()
        prev_best = best

    print()
    print(f"({len(sorted_exps)} experiments, {sum(len(r) for r in experiments.values())} total runs)")
    print("Values shown are MINIMUM across runs (best-case, per Casey Muratori).")


def diff_experiments(name_a, name_b):
    """Compare best metrics between two named experiments."""
    experiments = load_all()

    if name_a not in experiments:
        print(f"Experiment '{name_a}' not found. Available: {list(experiments.keys())}")
        return
    if name_b not in experiments:
        print(f"Experiment '{name_b}' not found. Available: {list(experiments.keys())}")
        return

    best_a = best_run(experiments[name_a])
    best_b = best_run(experiments[name_b])
    desc_a = experiments[name_a][0].get("description", "")
    desc_b = experiments[name_b][0].get("description", "")

    print(f"A: {name_a} ({len(experiments[name_a])} runs)")
    print(f"   {desc_a}")
    print(f"B: {name_b} ({len(experiments[name_b])} runs)")
    print(f"   {desc_b}")
    print()

    all_keys = sorted(set(list(best_a.keys()) + list(best_b.keys())))
    print(f"{'Metric':<30} {'A (min)':>12} {'B (min)':>12} {'Speedup':>10}")
    print("-" * 66)

    for key in all_keys:
        va = best_a.get(key)
        vb = best_b.get(key)
        if va is not None and vb is not None and va > 0:
            speedup = va / vb  # lower is better for time metrics
            marker = f"{speedup:.2f}x"
            print(f"{key:<30} {va:>12.4f} {vb:>12.4f} {marker:>10}")
        elif va is not None:
            print(f"{key:<30} {va:>12.4f} {'N/A':>12} {'':>10}")
        elif vb is not None:
            print(f"{key:<30} {'N/A':>12} {vb:>12.4f} {'':>10}")


def main():
    args = sys.argv[1:]

    if "--diff" in args:
        idx = args.index("--diff")
        if idx + 2 >= len(args):
            print("Usage: --diff <experiment_a> <experiment_b>")
            sys.exit(2)
        diff_experiments(args[idx + 1], args[idx + 2])
    elif "--metric" in args:
        idx = args.index("--metric")
        if idx + 1 >= len(args):
            print("Usage: --metric <filter>")
            sys.exit(2)
        show_all(metric_filter=args[idx + 1])
    else:
        show_all()


if __name__ == "__main__":
    main()
