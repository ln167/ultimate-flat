#!/usr/bin/env python3
"""
Regression baseline manager.
Save a baseline from test results, then compare future runs against it.

Usage:
    python baseline.py save --results test_results/
    python baseline.py compare --results test_results/ --baseline test_results/baseline.json

Requires Python 3.11+.
"""

import argparse
import json
import sys
from pathlib import Path


def collect_results(results_dir: Path) -> dict:
    """Collect all JSON reports from a results directory."""
    reports = {}
    for json_file in sorted(results_dir.glob("*.json")):
        if json_file.name == "baseline.json":
            continue
        try:
            with open(json_file) as f:
                reports[json_file.stem] = json.load(f)
        except json.JSONDecodeError:
            print(f"WARNING: Could not parse {json_file}")
    return reports


def save_baseline(results_dir: Path, baseline_path: Path):
    """Save current results as the baseline."""
    reports = collect_results(results_dir)
    if not reports:
        print("ERROR: No JSON reports found")
        sys.exit(1)

    baseline = {
        "version": 1,
        "tests": {},
    }
    for name, report in reports.items():
        summary = report.get("summary", {})
        counters = report.get("counters", {})
        baseline["tests"][name] = {
            "avg_frame_ms": summary.get("avg_frame_ms", 0),
            "p99_frame_ms": summary.get("p99_frame_ms", 0),
            "hitches": summary.get("hitches", 0),
            "severe_hitches": summary.get("severe_hitches", 0),
            "counters": {k: v.get("avg", 0) for k, v in counters.items()},
        }

    with open(baseline_path, "w") as f:
        json.dump(baseline, f, indent=2)
    print(f"Baseline saved: {len(reports)} tests -> {baseline_path}")


def compare_baseline(results_dir: Path, baseline_path: Path, threshold_pct: float = 10.0):
    """Compare current results against baseline."""
    if not baseline_path.exists():
        print(f"ERROR: Baseline not found: {baseline_path}")
        sys.exit(1)

    with open(baseline_path) as f:
        baseline = json.load(f)

    reports = collect_results(results_dir)
    if not reports:
        print("ERROR: No JSON reports found")
        sys.exit(1)

    regressions = 0

    for name, report in reports.items():
        base = baseline.get("tests", {}).get(name)
        if not base:
            print(f"  {name}: NEW (no baseline)")
            continue

        summary = report.get("summary", {})
        print(f"\n  {name}:")

        # Compare timing metrics (threshold-based)
        for metric in ["avg_frame_ms", "p99_frame_ms"]:
            old_val = base.get(metric, 0)
            new_val = summary.get(metric, 0)
            if old_val > 0:
                pct = (new_val - old_val) / old_val * 100
                status = "REGRESSION" if pct > threshold_pct else "OK"
                if status == "REGRESSION":
                    regressions += 1
                print(f"    {metric}: {old_val:.1f} -> {new_val:.1f}  ({pct:+.1f}%)  {status}")
            else:
                print(f"    {metric}: {old_val:.1f} -> {new_val:.1f}")

        # Compare integer metrics (any increase = regression)
        for metric in ["hitches", "severe_hitches"]:
            old_val = base.get(metric, 0)
            new_val = summary.get(metric, 0)
            if new_val > old_val:
                regressions += 1
                print(f"    {metric}: {old_val} -> {new_val}  REGRESSION")
            else:
                print(f"    {metric}: {old_val} -> {new_val}  OK")

    print(f"\n{'=' * 60}")
    if regressions:
        print(f"REGRESSIONS DETECTED: {regressions}")
    else:
        print("No regressions detected")
    print(f"{'=' * 60}")

    sys.exit(1 if regressions else 0)


def main():
    parser = argparse.ArgumentParser(description="Regression baseline manager")
    sub = parser.add_subparsers(dest="command", required=True)

    save_p = sub.add_parser("save", help="Save current results as baseline")
    save_p.add_argument("--results", default="test_results", help="Results directory")
    save_p.add_argument("--baseline", default="test_results/baseline.json", help="Baseline output path")

    compare_p = sub.add_parser("compare", help="Compare results against baseline")
    compare_p.add_argument("--results", default="test_results", help="Results directory")
    compare_p.add_argument("--baseline", default="test_results/baseline.json", help="Baseline path")
    compare_p.add_argument("--threshold", type=float, default=10.0, help="Regression threshold (%%)")

    args = parser.parse_args()

    if args.command == "save":
        save_baseline(Path(args.results), Path(args.baseline))
    elif args.command == "compare":
        compare_baseline(Path(args.results), Path(args.baseline), args.threshold)


if __name__ == "__main__":
    main()
