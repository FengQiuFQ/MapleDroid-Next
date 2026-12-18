# SPDX-License-Identifier: GPL-3.0-or-later
"""Anonymous numeric parsers and conservative comparison rules; no device I/O."""
import re


class Invalid(Exception):
    pass


def pairs(text):
    if not text.endswith("\n"):
        raise Invalid("partial_line")
    out = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) != 2 or parts[0] in out:
            raise Invalid("invalid_frame")
        out[parts[0]] = parts[1]
    return out


def uint(value):
    if not re.fullmatch(r"[0-9]{1,20}", str(value)):
        raise Invalid("invalid_number")
    return int(value)


def cpu_frame(text):
    p = pairs(text)
    allowed = {"begin_boottime_ms", "end_boottime_ms", "source", "inode", "usage_usec", "user_usec",
               "system_usec", "nr_throttled", "throttled_usec", "usage_nsec", "memavailable_kib",
               "uid_processes", "memory_psi_some_total_us", "memory_psi_full_total_us",
               "memory_psi_some_avg10", "memory_psi_full_avg10"}
    if set(p) - allowed or not {"begin_boottime_ms", "end_boottime_ms", "source"} <= p.keys():
        raise Invalid("cpu_schema")
    source = p.pop("source")
    if source not in ("missing", "cgroup_v2", "cpuacct_v1"):
        raise Invalid("cpu_source")
    result = {"source": source}
    for key, value in p.items():
        if value == "missing" and key == "uid_processes":
            result[key] = None
        elif key.endswith("avg10"):
            if not re.fullmatch(r"[0-9]+([.][0-9]+)?", value) or not 0 <= float(value) <= 100:
                raise Invalid("invalid_psi")
            result[key] = float(value)
        else:
            result[key] = uint(value)
    if result["end_boottime_ms"] < result["begin_boottime_ms"]:
        raise Invalid("clock_regressed")
    counter = "usage_usec" if source == "cgroup_v2" else "usage_nsec"
    if source != "missing" and not {"inode", counter} <= result.keys():
        raise Invalid("missing_cpu_counter")
    return result


def cpu_delta(begin, end):
    if begin["source"] == "missing" or end["source"] == "missing":
        raise Invalid("cpu_missing")
    if (begin["source"], begin["inode"]) != (end["source"], end["inode"]):
        raise Invalid("cgroup_changed")
    if end["begin_boottime_ms"] <= begin["end_boottime_ms"]:
        raise Invalid("cpu_clock_overlap")
    key, divisor = ("usage_usec", 1000) if begin["source"] == "cgroup_v2" else ("usage_nsec", 1000000)
    delta = end[key] - begin[key]
    if delta < 0:
        raise Invalid("cpu_counter_regressed")
    return delta / divisor


def meta_frame(text):
    p = pairs(text)
    if set(p) != {"B", "E", "THERM", "FOCUS"}:
        raise Invalid("meta_schema")
    if p["FOCUS"] not in ("app", "launcher", "other", "missing"):
        raise Invalid("focus_schema")
    b, e = uint(p["B"]), uint(p["E"])
    if e < b:
        raise Invalid("clock_regressed")
    return {"begin_ms": b, "end_ms": e, "thermal": None if p["THERM"] == "missing" else uint(p["THERM"]),
            "focus": p["FOCUS"]}


def pulse_frame(text):
    p = pairs(text)
    if set(p) != {"B", "E", "READY", "KERNELS"} or p["READY"] not in ("0", "1"):
        raise Invalid("pulse_schema")
    b, e, count = uint(p["B"]), uint(p["E"]), uint(p["KERNELS"])
    if e < b or count < 1:
        raise Invalid("pulse_state")
    return {"begin_ms": b, "end_ms": e, "fresh_home": p["READY"] == "1", "kernels": count}


PROBE_KEYS = ("v", "seq", "fok", "metadata", "eligible", "shortcut", "fallback", "cpu_ns", "wall_ns",
              "resolve_cpu_ns", "resolve_wall_ns", "query_cpu_ns")
PROBE_LINE = re.compile(r"^engfeyn[.]fok " + " ".join(key + r"=([0-9]+)" for key in PROBE_KEYS) + r"$")


def coverage(text, arm, minimum=16):
    if arm not in ("A-observe", "3047-observe"):
        if text:
            raise Invalid("probe_in_raw_arm")
        return {"status": "unknown_no_probe", "exact_call_count": None, "sampled_calls": 0}
    if not text.endswith("\n"):
        raise Invalid("partial_line")
    rows = text.splitlines()
    footer = re.fullmatch(r"COVERAGE ([0-9]+) ([0-9]+) ([0-9]+)", rows[-1]) if rows else None
    if not footer:
        raise Invalid("coverage_footer")
    total, malformed, capped = map(int, footer.groups())
    if malformed or capped or total != len(rows) - 1:
        raise Invalid("coverage_incomplete")
    counts = {key: 0 for key in ("fok", "metadata", "eligible", "shortcut", "fallback")}
    for line in rows[:-1]:
        match = PROBE_LINE.fullmatch(line)
        if not match:
            raise Invalid("coverage_schema")
        p = dict(zip(PROBE_KEYS, map(int, match.groups())))
        if p["v"] != 1 or p["seq"] % 64 != 1 or any(p[k] not in (0, 1) for k in counts):
            raise Invalid("coverage_values")
        if p["metadata"] > p["fok"] or p["eligible"] > min(p["fok"], p["metadata"]) or p["shortcut"] > p["eligible"]:
            raise Invalid("coverage_semantics")
        if p["shortcut"] and p["fallback"]:
            raise Invalid("coverage_semantics")
        if arm == "A-observe" and (p["shortcut"] or p["eligible"] and not p["fallback"]):
            raise Invalid("coverage_control")
        if arm == "3047-observe" and p["eligible"] and not p["shortcut"]:
            raise Invalid("coverage_candidate")
        for key in counts:
            counts[key] += p[key]
    hit = counts["eligible"] > 0 and (arm == "A-observe" or counts["shortcut"] > 0)
    return {"status": "confirmed_sampled" if hit and counts["fok"] >= minimum else "insufficient_sampled_evidence",
            "sampled_calls": total, "sampled": counts, "exact_call_count": None,
            "sampled_eligible_fraction_of_fok": counts["eligible"] / counts["fok"] if counts["fok"] else None,
            "minimum_sampled_fok": minimum, "inference": "1-in-64 TLS sample; zero observations do not prove an unused path"}


def workload_signature(record):
    if not record.get("complete") or not record.get("stopped") or record["mode"] != "raw":
        raise Invalid("incomplete_or_diagnostic")
    frames = record["frames"]
    if len(frames) != record["workload"]["frames"] or not frames or not frames[-1]["pulse"]["fresh_home"]:
        raise Invalid("workload_incomplete")
    thermals = [f["meta"]["thermal"] for f in frames]
    if None in thermals or len(set(thermals)) != 1:
        raise Invalid("thermal_changed")
    if any(f["meta"]["focus"] != "app" for f in frames):
        raise Invalid("focus_lost")
    if record.get("verified_kernel_inventory") != frames[-1]["pulse"]["kernels"]:
        raise Invalid("unverified_kernel_inventory")
    return (record["base"], record["workload"]["digest"], record["official_apk_sha256"],
            record["host_sha256"], record["relay_sha256"], frames[-1]["pulse"]["kernels"],
            thermals[0], record["command_counts"])
