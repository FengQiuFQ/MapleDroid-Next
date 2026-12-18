# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline complete-series comparisons. Missing coverage/CPU never becomes zero."""
import argparse
import json
from pathlib import Path
import statistics
import sys

from protocol import Invalid, cpu_delta, workload_signature


def comparable(records, psi_tolerance=3):
    signatures = [workload_signature(r) for r in records]
    if any(s != signatures[0] for s in signatures[1:]):
        raise Invalid("workload_or_thermal_mismatch")
    sources = {r["cpu_begin"]["source"] for r in records}
    if len(sources) != 1:
        raise Invalid("cpu_scope_mismatch")
    spans = [r["window_elapsed_ms"] for r in records]
    if max(spans) - min(spans) > 1000:
        raise Invalid("timed_window_mismatch")
    for end in ("cpu_begin", "cpu_end"):
        pressure = [r[end].get("memory_psi_full_avg10") for r in records]
        if None in pressure or max(pressure) - min(pressure) > psi_tolerance:
            raise Invalid("pressure_mismatch_or_missing")
    return [cpu_delta(r["cpu_begin"], r["cpu_end"]) for r in records]


def analyze_directory(path):
    path = Path(path)
    summary = json.loads((path / "summary.json").read_text(encoding="utf-8"))
    if not summary.get("complete") or not summary.get("stage_removed"):
        return {"accepted": False, "reason": "series_or_cleanup_incomplete"}
    records = [json.loads(p.read_text(encoding="utf-8")) for p in sorted(path.glob("trial-*.json"))]
    if [r["arm"] for r in records] != summary["planned_arms"] or not records:
        return {"accepted": False, "reason": "missing_trials"}
    topic, mode = summary["topic"], summary["mode"]
    if mode == "coverage":
        covered = all(r.get("complete") and r.get("stopped") and
                      r.get("coverage", {}).get("status") == "confirmed_sampled" for r in records)
        return {"topic": topic, "mode": mode, "accepted": covered,
                "reason": "sampled_hits_seen_in_each_arm" if covered else "coverage_insufficient_or_incomplete",
                "coverage": [r.get("coverage") for r in records], "exact_call_count": None,
                "cpu_used_as_performance_evidence": False}
    try:
        values = comparable(records)
        controls, block = records[:2], records[2:]
        if len(block) != 4 or any(r["arm"] != "A" for r in controls):
            raise Invalid("missing_AA_controls")
        control_cpu = values[:2]
        a = [value for r, value in zip(block, values[2:]) if r["arm"] == "A"]
        b = [value for r, value in zip(block, values[2:]) if r["arm"] == topic]
        if len(a) != 2 or len(b) != 2:
            raise Invalid("not_independent_ABBA")
        mean_a, mean_b = statistics.mean(a), statistics.mean(b)
        noise = abs(control_cpu[0] - control_cpu[1])
        return {"topic": topic, "mode": mode, "order": summary["order"], "accepted": True,
                "A_cpu_ms": a, "B_cpu_ms": b, "AA_cpu_ms": control_cpu, "AA_abs_difference_ms": noise,
                "A_mean_ms": mean_a, "B_mean_ms": mean_b, "A_minus_B_ms": mean_a - mean_b,
                "A_minus_B_percent": (mean_a - mean_b) / mean_a * 100 if mean_a else None,
                "signal_exceeds_local_AA_difference": mean_a - mean_b > noise,
                "scope": "whole official app UID over fixed window, including constant-schedule observer calls",
                "real_branch_coverage": "unknown_in_raw_kernel", "performance_acceptance": "pending_reverse_order_and_attribution"}
    except (Invalid, KeyError, TypeError, ValueError) as exc:
        return {"topic": topic, "mode": mode, "accepted": False,
                "reason": str(exc) if isinstance(exc, Invalid) else "invalid_record", "cpu_saving_ms": None}


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("sessions", nargs="+")
    p.add_argument("--out", required=True)
    args = p.parse_args(argv)
    try:
        results = [analyze_directory(path) for path in args.sessions]
        totals = {}
        for topic in ("3047", "3054", "3055"):
            raw = [r for r in results if r.get("topic") == topic and r.get("mode") == "raw" and r.get("accepted")]
            both = {r["order"] for r in raw} == {"ABBA", "BAAB"}
            repeatable = both and all(r["signal_exceeds_local_AA_difference"] for r in raw)
            cover = [r for r in results if r.get("topic") == topic and r.get("mode") == "coverage"]
            totals[topic] = {"valid_raw_series": len(raw), "both_orders": both,
                             "repeatable_UID_cpu_signal_over_AA": repeatable,
                             "sampled_coverage_confirmed": bool(cover) and all(r["accepted"] for r in cover),
                             "upstream_reply_ready": False,
                             "limit": "No UI-ready/FPS or pure-IPC claim; original evidence and maintainer gate still apply."}
        with Path(args.out).open("x", encoding="utf-8") as f:
            json.dump({"series": results, "topics": totals}, f, indent=2)
            f.write("\n")
        return 0
    except (OSError, ValueError, KeyError, TypeError):
        print("Analysis input incomplete or output exists; original records retained.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
