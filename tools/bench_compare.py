#!/usr/bin/env python3
"""Compare two benchmark JSON files and report metric deltas.

Usage:
    python tools/bench_compare.py <baseline.json> <current.json>

Prints each metric with absolute and percentage change.
Exit code 0 = all within tolerance, 1 = regression detected.
"""

import json
import sys

REGRESSION_THRESHOLD = 0.10  # 10% regression triggers failure


def load_benchmark(path: str) -> dict:
    with open(path, "r") as f:
        return json.load(f)


def compare(baseline: dict, current: dict) -> bool:
    """Compare metrics between baseline and current. Returns True if OK."""
    b_metrics = baseline.get("metrics", {})
    c_metrics = current.get("metrics", {})

    print(f"Baseline: {baseline.get('git_hash', '?')[:8]}  "
          f"({baseline.get('timestamp', '?')})")
    print(f"Current:  {current.get('git_hash', '?')[:8]}  "
          f"({current.get('timestamp', '?')})")
    print()

    # Config diff
    b_config = baseline.get("config", {})
    c_config = current.get("config", {})
    config_keys = sorted(set(list(b_config.keys()) + list(c_config.keys())))
    if config_keys:
        print("Config:")
        for k in config_keys:
            bv = b_config.get(k, "N/A")
            cv = c_config.get(k, "N/A")
            marker = "" if bv == cv else "  <-- CHANGED"
            print(f"  {k}: {bv} -> {cv}{marker}")
        print()

    # Metric comparison
    all_keys = sorted(set(list(b_metrics.keys()) + list(c_metrics.keys())))
    if not all_keys:
        print("No metrics to compare.")
        return True

    ok = True
    print(f"{'Metric':<30} {'Baseline':>12} {'Current':>12} {'Delta':>12} {'%':>8}")
    print("-" * 78)

    for key in all_keys:
        bv = b_metrics.get(key)
        cv = c_metrics.get(key)

        if bv is None:
            print(f"{key:<30} {'N/A':>12} {cv:>12.4f} {'(new)':>12} {'':>8}")
            continue
        if cv is None:
            print(f"{key:<30} {bv:>12.4f} {'N/A':>12} {'(gone)':>12} {'':>8}")
            continue

        delta = cv - bv
        if abs(bv) > 1e-12:
            pct = delta / abs(bv) * 100.0
        else:
            pct = 0.0

        # For time-like metrics, positive delta = regression (slower)
        # Flag if above threshold
        regressed = False
        if abs(bv) > 1e-12 and (delta / abs(bv)) > REGRESSION_THRESHOLD:
            regressed = True
            ok = False

        marker = " *** REGRESSION" if regressed else ""
        print(f"{key:<30} {bv:>12.4f} {cv:>12.4f} {delta:>+12.4f} {pct:>+7.1f}%{marker}")

    print()
    if ok:
        print("OK: No regressions detected.")
    else:
        print(f"FAIL: Regressions above {REGRESSION_THRESHOLD*100:.0f}% threshold detected.")

    return ok


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)

    baseline = load_benchmark(sys.argv[1])
    current = load_benchmark(sys.argv[2])
    ok = compare(baseline, current)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
