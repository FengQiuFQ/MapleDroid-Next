# SPDX-License-Identifier: GPL-3.0-or-later
"""Score headerless CSV files with 60 signed pixel steps per swipe, one swipe per row."""

import argparse
import csv
import json
import math
from pathlib import Path


def motion(steps):
    """Count held slots bracketed by motion in the same direction. NaN breaks a run."""
    held = 0
    last = None
    for i, step in enumerate(steps):
        if math.isnan(step):
            last = None
        elif abs(step) >= 0.45:
            if last is not None and steps[last] * step > 0:
                held += i - last - 1
            last = i

    ratios = []
    for i in range(5, len(steps) - 5):
        # Match the 11-tap convolution. A window containing NaN is unscored.
        mean = 0.0
        for step in steps[i - 5:i + 6]:
            mean += step * (1 / 11)
        if abs(mean) >= 0.45:
            ratios.append(steps[i] / mean)
    scored = len(ratios)
    mae = round(sum(abs(r - 1) for r in ratios) / scored * 100, 2) if scored else None
    return dict(held=held, jumps=sum(r > 1.5 for r in ratios), scored=scored, mae_pct=mae)


def summarize(stream):
    totals = dict(slots=0, unknown=0, held=0, jumps=0, scored=0)
    weighted = 0.0
    for line, row in enumerate(csv.reader(stream, strict=True), 1):
        if len(row) != 60:
            raise ValueError(f"row {line} has {len(row)} steps, expected 60")
        try:
            steps = list(map(float, row))
        except ValueError:
            raise ValueError(f"row {line} contains a non-numeric step") from None
        if any(map(math.isinf, steps)):
            raise ValueError(f"row {line} contains infinity")
        result = motion(steps)
        totals["slots"] += len(steps)
        totals["unknown"] += sum(map(math.isnan, steps))
        for key in ("held", "jumps", "scored"):
            totals[key] += result[key]
        # Weight the two-decimal swipe MAEs by the number of valid centers.
        weighted += (result["mae_pct"] or 0) * result["scored"]
    if not totals["slots"]:
        raise ValueError("empty CSV")
    totals["mae_pct"] = round(weighted / totals["scored"], 3) if totals["scored"] else None
    return totals


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    for path in parser.parse_args().files:
        try:
            with path.open(encoding="utf-8-sig", newline="") as stream:
                print(json.dumps(dict(file=path.name, **summarize(stream)), allow_nan=False))
        except (OSError, ValueError, csv.Error) as error:
            parser.error(f"{path.name}: {error}")
