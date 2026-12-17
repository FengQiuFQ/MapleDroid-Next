#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure Host swap phases and join control receipts by exact sequence, never proximity."""

import argparse
from collections import defaultdict
import json

FIELDS = ("begin", "since", "surface", "wait_port", "wait_value", "release_port", "release_value",
          "ready", "before", "posted", "copy_end", "signal", "end", "seq", "result")


def numbers(values, count):
    if len(values) != count:
        raise ValueError("truncated numeric flow record")
    row = tuple(map(int, values))
    if any(v < 0 or v >= 1 << 64 for v in row):
        raise ValueError("numeric flow value outside uint64")
    return row


def report(host, trace):
    sessions, swaps = [], []
    presents, takes, copies = (defaultdict(list) for _ in range(3))
    for line in host:
        words = line.split()
        if words[:2] == ["gpu-host:", "flow-session"]:
            sessions.append(numbers(words[2:], 3))
        elif words[:2] == ["gpu-host:", "presentflow"]:
            seq, *values = numbers(words[2:], 5)
            presents[seq].append(values)
        elif words[:2] == ["gpu-host:", "swapflow"]:
            swaps.append(dict(zip(FIELDS, numbers(words[2:], len(FIELDS)))))
    if len(sessions) != 1 or sessions[0][0] != 1 or not all(sessions[0][1:]):
        raise ValueError("need one v1 flow-session; missing or mixed Host sessions")
    for line in trace:
        words = line.split()
        if len(words) >= 3 and words[2] in ("r0take", "r0post"):
            values = numbers(words[:2] + words[3:], 5)
            at, _, kind, seq, payload = values
            if words[2] == "r0take" and kind == 6:
                takes[seq].append((at, payload >> 32))
            elif words[2] == "r0post" and kind == 0x49444350:
                copies[seq].append(at)
    counts = defaultdict(int)
    for s in swaps:
        if s["seq"]:
            counts[s["seq"]] += 1
    rows, repeat_keys = [], defaultdict(list)
    for s in swaps:
        begin, ready, before, posted, done, signal, end, seq, result = (
            s[k] for k in ("begin", "ready", "before", "posted", "copy_end", "signal", "end", "seq", "result"))
        if not (sessions[0][2] <= begin <= ready <= end and 1 <= result <= 5 and 0 < s["surface"] <= 0xffffffff):
            raise ValueError("invalid swap bounds or result")
        if any((before, posted, done, seq)):
            if not (seq and ready <= before <= posted <= done <= end):
                raise ValueError("incomplete or reversed present phases")
        if (result == 1 and any((before, posted, done, seq, signal)) or
                result >= 3 and not seq or result < 4 and signal or
                result >= 4 and not (seq and done <= signal <= end and signal)):
            raise ValueError("swap result disagrees with attempted phases")
        row = dict(s)
        row["ms"] = {"wait": (ready - begin) / 1e6, "total": (end - begin) / 1e6,
                     "before_post": (before - ready) / 1e6 if seq else None,
                     "post": (posted - before) / 1e6 if seq else None,
                     "copy_wait": (done - posted) / 1e6 if seq else None,
                     "after_copy": (signal - done) / 1e6 if signal else None,
                     "release": (end - signal) / 1e6 if signal else None}
        row["control"] = "not_posted"
        if seq:
            row["control"] = "unresolved"
            p, t, c = presents[seq], takes[seq], copies[seq]
            if counts[seq] == len(p) == len(t) == 1:
                transaction, surface, serial, gen = p[0]
                at, seen_surface = t[0]
                if (transaction and surface == seen_surface == s["surface"] and before <= at <= done and
                        (result < 4 or len(c) == 1 and at <= c[0] <= done)):
                    row.update(control="taken", transaction=transaction, serial=serial, cpu_gen=gen,
                               taken_ns=at, idcp_ns=c[0] if len(c) == 1 else None)
                    if serial and result >= 4:
                        # Same fences and CPU generation are only a candidate: GPU writes can still differ.
                        key = (serial, gen, *(s[k] for k in ("wait_port", "wait_value", "release_port", "release_value")))
                        repeat_keys[key].append(seq)
        rows.append(row)
    return {"session": sessions[0], "swaps": rows,
            "repeated_request_candidates": [seqs for seqs in repeat_keys.values() if len(seqs) > 1]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("trace", help="same process session's MONOTONIC runtime trace")
    args = parser.parse_args()
    try:
        with open(args.host, encoding="utf-8") as host, open(args.trace, encoding="utf-8") as trace:
            print(json.dumps(report(host, trace), indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f"swap-flow: {error}\n")


if __name__ == "__main__":
    main()
