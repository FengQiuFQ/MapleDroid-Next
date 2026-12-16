#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Join numeric declarations to same-session runtime cenc records, never by proximity."""

import argparse
from collections import defaultdict
import json


def parse(host, trace):
    encoded = defaultdict(list)
    for line in trace:
        fields = line.split()
        if len(fields) >= 6 and fields[2] == "cenc":
            queue, seq, size = map(int, fields[3:6])
            encoded[queue, seq].append(size + 40)  # cenc excludes the wire command header
    records = defaultdict(list)
    for line in host:
        if not line.startswith("gpu-host: flow "):
            continue
        fields = line.split()
        if len(fields) < 6:
            raise ValueError("truncated flow line")
        _, _, queue, seq, size, mask, *items = fields
        records[int(queue), int(seq)].append((int(size), mask, items))
    matched = {}
    for key, rows in records.items():
        if len(rows) != 1:
            continue
        size, mask, items = rows[0]
        if encoded.get(key) != [size] or mask not in ("0", "1", "2", "3"):
            continue
        targets, uses = [], {}
        for item in items:
            kind = item[0]
            values = tuple(map(int, item[1:].split(":")))
            if any(v < 0 or v >= 1 << 64 for v in values):
                break
            if kind == "u" and len(values) == 3 and values[0] and values[0] not in uses:
                uses[values[0]] = values[1:]
            elif kind == "s" and len(values) == 2 and int(mask) & 1:
                targets.append(values)
            elif kind == "c" and len(values) == 2 and int(mask) & 2:
                continue
            else:
                break
        else:
            matched[key] = targets, uses
    return matched, len(encoded)


def edges(matched):
    """Candidate declared writer/read pairs; not proof of sampling or safe reordering."""
    for consumer, (targets, uses) in matched.items():
        for producer in targets:
            if producer not in matched or producer[0] == consumer[0] or targets.count(producer) != 1:
                continue
            _, writers = matched[producer]
            # Unknown bits, refill, read/write aliases and newer CPU writes are excluded.
            common = [s for s, (gen, flags) in uses.items()
                      if flags == 0 and writers.get(s) == (gen, 1)]
            if len(common) == 1:
                yield {"producer": producer, "consumer": consumer, "serial": common[0]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("trace", help="same GPU host process session; never concatenate restarts")
    args = parser.parse_args()
    try:
        with open(args.host, encoding="utf-8") as host, open(args.trace, encoding="utf-8") as trace:
            matched, seen = parse(host, trace)
        print(json.dumps({"matched": len(matched), "seen_cenc": seen,
                          "declared_candidates": list(edges(matched))}, indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f"surface-flow: {error}\n")


if __name__ == "__main__":
    main()
