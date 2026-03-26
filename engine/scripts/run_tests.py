#!/usr/bin/env python3
"""
Engine test battery runner.
Discovers test_*.txt scripts, runs the game exe with each, collects JSON reports.

Usage:
    python run_tests.py --exe build/release/game.exe --scripts tests/harness/ --output test_results/
    python run_tests.py --exe build/release/game.exe --scripts tests/ --timeout 60 --thresholds tests/thresholds.json

Requires Python 3.11+.
"""

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path


def discover_scripts(scripts_dir: Path) -> list[Path]:
    """Find all test_*.txt files recursively."""
    return sorted(scripts_dir.rglob("test_*.txt")) + sorted(scripts_dir.rglob("example_test.txt"))


def run_test(exe: Path, script: Path, output_dir: Path, timeout: int) -> dict:
    """Run a single test script, return result dict."""
    script_name = script.name
    json_path = output_dir / f"{script.stem}.json"

    # Ensure output_dir path doesn't have trailing slash issues
    out_str = str(output_dir.resolve())

    cmd = [
        str(exe.resolve()),
        "--test", str(script.resolve()),
        "--test-output", out_str,
    ]

    result = {
        "script": script_name,
        "status": "UNKNOWN",
        "duration_s": 0.0,
        "report": None,
    }

    start = time.time()
    try:
        proc = subprocess.run(
            cmd, capture_output=True, text=True, timeout=timeout
        )
        result["duration_s"] = time.time() - start

        if proc.returncode != 0:
            result["status"] = "CRASH"
            result["stderr"] = proc.stderr[:500]
            return result

    except subprocess.TimeoutExpired:
        result["duration_s"] = timeout
        result["status"] = "TIMEOUT"
        return result

    # Try to read JSON report
    # The exe writes to output_dir/report.json; rename to script-specific name
    generic_json = output_dir / "report.json"
    if generic_json.exists():
        if json_path.exists():
            json_path.unlink()  # remove old result
        generic_json.rename(json_path)

    if json_path.exists():
        try:
            with open(json_path) as f:
                result["report"] = json.load(f)
            result["status"] = "OK"
        except json.JSONDecodeError:
            result["status"] = "BAD_JSON"
    else:
        result["status"] = "NO_REPORT"

    return result


def evaluate(result: dict, thresholds: dict) -> str:
    """Evaluate a test result against thresholds. Returns PASS/FAIL/WARN."""
    if result["status"] != "OK":
        return "FAIL"

    report = result["report"]
    summary = report.get("summary", {})

    fails = []
    if summary.get("avg_frame_ms", 0) > thresholds.get("max_avg_frame_ms", 999):
        fails.append(f"avg={summary['avg_frame_ms']:.1f}ms")
    if summary.get("p99_frame_ms", 0) > thresholds.get("max_p99_frame_ms", 999):
        fails.append(f"p99={summary['p99_frame_ms']:.1f}ms")
    if summary.get("hitches", 0) > thresholds.get("max_hitches", 999):
        fails.append(f"hitches={summary['hitches']}")
    if summary.get("severe_hitches", 0) > thresholds.get("max_severe_hitches", 999):
        fails.append(f"severe={summary['severe_hitches']}")

    return "FAIL" if fails else "PASS"


def main():
    parser = argparse.ArgumentParser(description="Engine test battery runner")
    parser.add_argument("--exe", required=True, help="Path to game executable")
    parser.add_argument("--scripts", required=True, help="Directory containing test_*.txt scripts")
    parser.add_argument("--output", default="test_results", help="Output directory for JSON reports")
    parser.add_argument("--timeout", type=int, default=120, help="Per-script timeout in seconds")
    parser.add_argument("--thresholds", help="Path to thresholds JSON file")
    args = parser.parse_args()

    exe = Path(args.exe)
    scripts_dir = Path(args.scripts)
    output_dir = Path(args.output)
    output_dir.mkdir(parents=True, exist_ok=True)

    if not exe.exists():
        print(f"ERROR: Executable not found: {exe}")
        sys.exit(1)

    scripts = discover_scripts(scripts_dir)
    if not scripts:
        print(f"ERROR: No test scripts found in {scripts_dir}")
        sys.exit(1)

    # Load thresholds
    thresholds = {
        "max_avg_frame_ms": 20.0,
        "max_p99_frame_ms": 25.0,
        "max_hitches": 5,
        "max_severe_hitches": 0,
    }
    if args.thresholds and Path(args.thresholds).exists():
        with open(args.thresholds) as f:
            thresholds.update(json.load(f))

    # Run tests
    results = []
    for script in scripts:
        print(f"Running {script.name}...", end=" ", flush=True)
        result = run_test(exe, script, output_dir, args.timeout)
        verdict = evaluate(result, thresholds)
        result["verdict"] = verdict
        results.append(result)

        summary = (result.get("report") or {}).get("summary", {})
        if result["status"] == "OK":
            print(f"{verdict}  avg={summary.get('avg_frame_ms', 0):.1f}ms  "
                  f"p99={summary.get('p99_frame_ms', 0):.1f}ms  "
                  f"hitches={summary.get('hitches', 0)}  "
                  f"({result['duration_s']:.1f}s)")
        else:
            print(f"FAIL  ({result['status']}, {result['duration_s']:.1f}s)")

    # Summary
    passed = sum(1 for r in results if r["verdict"] == "PASS")
    failed = len(results) - passed
    print(f"\n{'=' * 60}")
    print(f"{passed}/{len(results)} PASSED, {failed} FAILED")
    print(f"{'=' * 60}")

    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
