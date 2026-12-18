# SPDX-License-Identifier: GPL-3.0-or-later
"""Narrow Perfetto PSI decoder. No adb, proc reads, trace processor or SDK shim."""
CONFIG = b'''buffers { size_kb: 64 fill_policy: DISCARD }
duration_ms: 12000
builtin_data_sources {
  disable_clock_snapshotting: true
  disable_trace_config: true
  disable_system_info: true
  disable_service_events: true
  primary_trace_clock: BUILTIN_CLOCK_BOOTTIME
}
data_sources { config {
  name: "linux.sys_stats"
  sys_stats_config { psi_period_ms: 1000 }
} }
'''
MAX_BYTES = 262144
NAMES = {1: "cpu_some", 2: "cpu_full", 3: "io_some", 4: "io_full",
         5: "memory_some", 6: "memory_full"}


class PSIError(Exception):
    pass


def missing(reason):
    return {"status": "missing", "reason": reason, "source": "perfetto/linux.sys_stats",
            "scope": "whole_device", "actual_elapsed_ms": None, "delta_ns": None,
            "stall_percent": None, "avg10": None, "avg10_status": "not_sampled_by_source"}


def varint(data, offset):
    value = 0
    for shift in range(0, 70, 7):
        if offset >= len(data):
            raise PSIError("partial_protobuf")
        byte = data[offset]; offset += 1
        if shift == 63 and byte > 1:
            raise PSIError("varint_overflow")
        value |= (byte & 127) << shift
        if byte < 128:
            return value, offset
    raise PSIError("varint_overflow")


def fields(data):
    offset = 0
    while offset < len(data):
        tag, offset = varint(data, offset)
        number, wire = tag >> 3, tag & 7
        if not number:
            raise PSIError("invalid_field")
        if wire == 0:
            value, offset = varint(data, offset)
        elif wire in (1, 2, 5):
            size, offset = varint(data, offset) if wire == 2 else (8 if wire == 1 else 4, offset)
            if size > len(data) - offset:
                raise PSIError("partial_protobuf")
            value = data[offset:offset + size]; offset += size
        else:
            raise PSIError("unsupported_wire")
        yield number, wire, value


def unique(data):
    out = {}
    for number, wire, value in fields(data):
        if number in out:
            raise PSIError("duplicate_field")
        out[number] = (wire, value)
    return out


def sample(data, timestamp):
    totals, end = {}, None
    for number, wire, value in fields(data):
        if number == 9 and wire == 0 and end is None:
            end = value
        elif number == 14 and wire == 2:
            p = unique(value)
            if set(p) != {1, 2} or p[1][0] or p[2][0] or p[1][1] not in NAMES:
                raise PSIError("psi_schema")
            key = NAMES[p[1][1]]
            if key in totals:
                raise PSIError("duplicate_resource")
            totals[key] = p[2][1]
        else:
            raise PSIError("non_psi_sys_stats")
    if not {"memory_some", "memory_full"} <= totals.keys():
        raise PSIError("memory_psi_missing")
    if end is None or not timestamp <= end <= timestamp + 100_000_000:
        raise PSIError("collection_clock_or_duration")
    return {"timestamp_ns": timestamp, "collection_end_ns": end, "total_ns": totals}


def decode(data):
    if not data:
        raise PSIError("empty_trace")
    if len(data) > MAX_BYTES:
        raise PSIError("trace_limit")
    rows, sequences, discarded_prefix = [], set(), 0
    # The service also emits resync/schema/provenance bookkeeping independently
    # of data sources. These contain no sampled process/events in this session.
    # They are discarded, never exported. All event/process/system-info sources fail closed.
    numeric = {3, 8, 10, 13, 42, 58, 79, 87}
    for number, wire, value in fields(data):
        if (number, wire) != (1, 2):
            raise PSIError("trace_envelope")
        p = unique(value)
        if any(k not in numeric | {7, 35, 36, 72, 89, 124} or w != (0 if k in numeric else 2)
               for k, (w, _) in p.items()):
            raise PSIError("unexpected_trace_source")
        if p.get(13, (0, 0))[1] & ~1:
            raise PSIError("packet_loss_or_incremental_state")
        if p.get(58, (0, 6))[1] != 6:
            raise PSIError("unsupported_clock")
        if 7 not in p:
            continue
        # The service marks the first writer packet as a lost prefix. Exclude
        # it entirely, then require a fresh complete 10s window. A loss after
        # any accepted sample invalidates the stream instead of bridging it.
        if p.get(42, (0, 0))[1]:
            if rows:
                raise PSIError("packet_loss_or_incremental_state")
            discarded_prefix += 1
            continue
        if 8 not in p or not p[8][1]:
            raise PSIError("missing_timestamp")
        sequences.add(p.get(10, (0, 0))[1])
        rows.append(sample(p[7][1], p[8][1]))
    if len(sequences) != 1 or len(rows) < 11:
        raise PSIError("no_complete_10s_window")
    for a, b in zip(rows, rows[1:]):
        elapsed = b["timestamp_ns"] - a["timestamp_ns"]
        if not 500_000_000 <= elapsed <= 1_500_000_000:
            raise PSIError("sample_gap_or_clock")
        if a["total_ns"].keys() != b["total_ns"].keys():
            raise PSIError("resource_set_changed")
        if any(b["total_ns"][k] < v for k, v in a["total_ns"].items()):
            raise PSIError("counter_regressed")
    pairs = [(a, b) for i, a in enumerate(rows) for b in rows[i + 1:]
             if 9_750_000_000 <= b["timestamp_ns"] - a["timestamp_ns"] <= 10_250_000_000]
    if not pairs:
        raise PSIError("no_complete_10s_window")
    a, b = min(pairs, key=lambda pair: abs(pair[1]["timestamp_ns"] - pair[0]["timestamp_ns"] - 10_000_000_000))
    elapsed = b["timestamp_ns"] - a["timestamp_ns"]
    delta = {k: b["total_ns"][k] - v for k, v in a["total_ns"].items()}
    uncertainty = a["collection_end_ns"] - a["timestamp_ns"] + b["collection_end_ns"] - b["timestamp_ns"]
    if any(v > elapsed + uncertainty for k, v in delta.items() if k.startswith("memory_")):
        raise PSIError("impossible_memory_delta")
    return {"status": "measured", "source": "perfetto/linux.sys_stats", "scope": "whole_device",
            "metric": "counter_delta_over_observed_elapsed", "samples": len(rows),
            "discarded_prefix_samples": discarded_prefix,
            "start_ns": a["timestamp_ns"], "end_ns": b["timestamp_ns"],
            "actual_elapsed_ms": elapsed / 1_000_000, "collection_uncertainty_ms": uncertainty / 1_000_000,
            "delta_ns": delta, "stall_percent": {k: 100 * v / elapsed for k, v in delta.items()},
            "avg10": None, "avg10_status": "not_sampled_by_source"}


def observe(data):
    try:
        return decode(data)
    except PSIError as exc:
        return missing(str(exc))
