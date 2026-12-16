#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Score full and sustained shade windows from reviewed, numeric visible-content samples."""

import argparse
import json
import math
import statistics


def score(samples, coverage, start, end):
    if not 0 <= start < end:
        raise ValueError("invalid window")
    if any(a < 0 or b <= a for a, b in coverage):
        raise ValueError("invalid coverage")
    if any(a[1] > b[0] for a, b in zip(coverage, coverage[1:])):
        raise ValueError("coverage must be ordered and disjoint")
    if any(t < 0 or not isinstance(image, int) or image < 0 for t, image in samples):
        raise ValueError("samples need a nonnegative time and reviewed numeric image identity")
    if any(a[0] >= b[0] for a, b in zip(samples, samples[1:])):
        raise ValueError("samples must be strictly increasing")
    covered = start
    for a, b in coverage:
        if a <= covered < b:
            covered = b
    if covered < end:
        return {"status": "capture_gap", "effective_fps": None}
    previous = [s for s in samples if s[0] <= start]
    if not previous:
        return {"status": "missing_initial_image", "effective_fps": None}
    # The last observation must be in the same covered segment as the window's
    # beginning. Never carry an image through a capture hole.
    at, image = previous[-1]
    if not any(a <= at <= start < b for a, b in coverage):
        return {"status": "missing_initial_image", "effective_fps": None}
    changes, repeats = [], 0
    for t, current in samples:
        if not start < t < end:
            continue
        if current != image:
            changes.append(t)
        else:
            repeats += 1
        image = current
    # Include the held image at both edges. A long idle tail stays in the full
    # window; no speed threshold silently removes it from the denominator.
    boundaries = [start, *changes, end]
    gaps = sorted(b - a for a, b in zip(boundaries, boundaries[1:]))
    return {"status": "complete", "duration_ms": (end - start) / 1e6,
            "visible_changes": len(changes), "effective_fps": len(changes) * 1e9 / (end - start),
            "observed_repeats": repeats, "median_hold_ms": statistics.median(gaps) / 1e6,
            "p99_hold_ms": gaps[math.ceil(0.99 * len(gaps)) - 1] / 1e6,
            "max_hold_ms": gaps[-1] / 1e6, "holds_over_50ms": sum(g > 50_000_000 for g in gaps)}


def report(record):
    # Inputs are derived from real panel/video observations, not bare presents or
    # exact pixel hashes (noise can make an unchanged image look different).
    if set(record["windows_ns"]) != {"full", "sustained"}:
        raise ValueError("both full and sustained windows are required")
    full = record["windows_ns"]["full"]
    active = record["windows_ns"]["sustained"]
    if not full[0] <= active[0] < active[1] <= full[1]:
        raise ValueError("sustained window must lie within the full window")
    return {"run": record["run"], "metadata": record["metadata"],
            "windows": {name: score(record["samples"], record["coverage_ns"], *bounds)
                        for name, bounds in record["windows_ns"].items()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", help="reviewed JSON, schema in docs/maple-next/shade-acceptance.md")
    args = parser.parse_args()
    try:
        with open(args.capture, encoding="utf-8") as source:
            result = report(json.load(source))
        print(json.dumps(result, indent=2, ensure_ascii=False))
    except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
        parser.exit(1, f"shade-windows: {error}\n")


if __name__ == "__main__":
    main()
