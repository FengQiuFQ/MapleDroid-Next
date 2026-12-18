# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only synthetic PSI, real host pipes and modeled lifecycle; no phone."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import collect
import psi
import transport
from transport import ready
from protocol import Invalid
import test_ready2 as old


def vi(n):
    data = bytearray()
    while n >= 128:
        data.append((n & 127) | 128); n >>= 7
    return bytes(data) + bytes([n])


def integer(k, n):
    return vi(k << 3) + vi(n)


def blob(k, data):
    return vi((k << 3) | 2) + vi(len(data)) + data


def trace(count=12, step=1_000_000_000, stall=10_000_000, resources=(5, 6),
          clock=6, extra=b"", regression=False, end_offset=1000):
    data = b""
    for i in range(count):
        timestamp = 100_000_000_000 + i * step
        total = 1_000_000_000 + i * stall
        if regression and i == 4:
            total = 1
        stats = integer(9, timestamp + end_offset)
        for resource in resources:
            stats += blob(14, integer(1, resource) + integer(2, total))
        data += blob(1, integer(8, timestamp) + integer(58, clock) + integer(10, 2) + blob(7, stats) + extra)
    return data


class PSITests(unittest.TestCase):
    def test_real_ns_interval_is_not_avg10(self):
        p = psi.decode(trace(step=1_010_000_000))
        self.assertEqual(p["actual_elapsed_ms"], 10100)
        self.assertEqual(p["delta_ns"]["memory_full"], 100_000_000)
        self.assertAlmostEqual(p["stall_percent"]["memory_full"], 100 / 101)
        self.assertIsNone(p["avg10"])
        self.assertEqual(p["avg10_status"], "not_sampled_by_source")

    def test_genuine_zero_requires_complete_counter_samples(self):
        p = psi.decode(trace(stall=0))
        self.assertEqual(p["stall_percent"]["memory_full"], 0)
        self.assertIsNone(psi.observe(b"")["stall_percent"])
        self.assertIsNone(psi.observe(trace(resources=(1, 2)))["delta_ns"])

    def test_truncation_at_every_byte_is_not_synthesized(self):
        packet = trace(count=1)
        for end in range(len(packet)):
            self.assertEqual(psi.observe(packet[:end])["status"], "missing")
        self.assertEqual(psi.observe(trace()[:-1])["reason"], "partial_protobuf")

    def test_counter_regression_clock_gap_and_short_window(self):
        for data in (trace(regression=True), trace(clock=3), trace(step=2_000_000_000),
                     trace(count=10), trace(end_offset=200_000_000)):
            with self.subTest(data=data[:12]):
                self.assertEqual(psi.observe(data)["status"], "missing")

    def test_reject_other_sources_and_packet_loss(self):
        for extra in (blob(2, b"private-name"), blob(9, b"process"), blob(45, b"system"),
                      blob(6, b"clock"), integer(42, 1), blob(59, b"defaults")):
            self.assertEqual(psi.observe(trace(extra=extra))["status"], "missing")

    def test_reject_extra_sysstats_fields_missing_totals_and_duplicates(self):
        for stats in (integer(9, 100) + blob(1, b"memory"),
                      integer(9, 100) + blob(14, integer(1, 6)),
                      integer(9, 100) + blob(14, integer(1, 6) + integer(2, 0)) * 2):
            self.assertEqual(psi.observe(blob(1, integer(8, 100) + blob(7, stats)))["status"], "missing")

    def test_limit_overflow_and_impossible_memory_values(self):
        for data in (b"x" * (psi.MAX_BYTES + 1), b"\xff" * 12, trace(stall=2_000_000_000)):
            self.assertEqual(psi.observe(data)["status"], "missing")

    def test_all_six_psi_counters_allowed_metadata_not_retained(self):
        data = trace(resources=tuple(range(1, 7))) + blob(1, blob(89, integer(1, 5)))
        p = psi.decode(data)
        self.assertEqual(set(p["delta_ns"]), set(psi.NAMES.values()))
        self.assertNotIn("uid", json.dumps(p))
        self.assertNotIn("trace_uuid", json.dumps(p))

    def test_service_resync_schema_provenance_are_not_other_sources(self):
        data = trace() + b"".join(blob(1, blob(n, b"discarded-bookkeeping")) for n in (35, 36, 72, 89, 124))
        p = psi.decode(data)
        self.assertEqual(p["status"], "measured")
        self.assertNotIn("discarded-bookkeeping", json.dumps(p))

    def test_initial_lost_prefix_is_excluded_mid_window_loss_rejected(self):
        packets = [value for _, _, value in psi.fields(trace())]
        def encoded(at):
            return b"".join(blob(1, value + (integer(42, 1) if i == at else b""))
                            for i, value in enumerate(packets))
        p = psi.decode(encoded(0))
        self.assertEqual(p["discarded_prefix_samples"], 1)
        self.assertEqual(p["samples"], 11)
        self.assertEqual(p["actual_elapsed_ms"], 10000)
        self.assertEqual(psi.observe(encoded(4))["status"], "missing")

    def test_only_one_psi_data_source_and_no_other_poller(self):
        self.assertEqual(psi.CONFIG.count(b"name:"), 1)
        self.assertIn(b'"linux.sys_stats"', psi.CONFIG)
        self.assertEqual(psi.CONFIG.count(b"period_ms:"), 1)
        self.assertIn(b"psi_period_ms: 1000", psi.CONFIG)
        for excluded in (b"ftrace", b"process_stats", b"atrace", b"meminfo", b"vmstat"):
            self.assertNotIn(excluded, psi.CONFIG)


class TransportTests(unittest.TestCase):
    def client(self, out, deadline=4):
        args = SimpleNamespace(adb="fake-adb", serial="synthetic-only", deadline=deadline, out=str(out))
        state = {"session": "synthetic-only", "token": "a" * 24, "uid": 10691,
                 "libdir": "/data/app/test/dev.idroid.panel-test/lib/arm64"}
        return transport.Client(args, state)

    def process(self, source, seen):
        real = subprocess.Popen
        def create(argv, **kwargs):
            seen.append(argv)
            return real([sys.executable, "-c", source], **kwargs)
        return patch.object(transport.subprocess, "Popen", side_effect=create)

    def test_shell_T_stdin_works_and_text_normalization_is_separate(self):
        with tempfile.TemporaryDirectory() as t:
            c, seen = self.client(t), []
            source = 'import sys; sys.stdout.buffer.write(sys.stdin.buffer.read()+b"\\r\\r\\n")'
            with self.process(source, seen):
                self.assertEqual(c.execute(["exec-out", "sh -s"], b"FRAME"), "FRAME\n")
            self.assertEqual(seen[0][3:5], ["shell", "-T"])

    def test_binary_trace_bytes_are_never_CRLF_normalized(self):
        with tempfile.TemporaryDirectory() as t:
            c = self.client(t)
            data = b"\xff\r\n\r\r\n\x00\x0a"
            with self.process('import sys; sys.stdout.buffer.write(sys.stdin.buffer.read())', []):
                self.assertEqual(c._run(["shell", "-T", "perfetto"], data), data)

    def test_silent_and_partial_line_have_hard_deadline(self):
        for source in ('import time; time.sleep(5)',
                       'import sys,time; sys.stdout.write("half"); sys.stdout.flush(); time.sleep(5)'):
            with tempfile.TemporaryDirectory() as t:
                c, started = self.client(t), time.monotonic()
                with self.process(source, []), self.assertRaisesRegex(Invalid, "adb_timeout"):
                    c.execute(["exec-out", "sh -s"], timeout=0.15)
                self.assertLess(time.monotonic() - started, 1.5)

    def test_inherited_open_pipe_is_bounded(self):
        source = 'import subprocess,sys; subprocess.Popen([sys.executable,"-c","import time; time.sleep(1)"])'
        with tempfile.TemporaryDirectory() as t:
            c, started = self.client(t), time.monotonic()
            with self.process(source, []), self.assertRaisesRegex(Invalid, "adb_timeout"):
                c.execute(["shell", "sh -s"], timeout=0.15)
            self.assertLess(time.monotonic() - started, 1.5)

    def test_output_limit_and_stop_are_bounded(self):
        with tempfile.TemporaryDirectory() as t:
            c = self.client(t)
            with self.process('import sys; sys.stdout.buffer.write(b"a"*65536)', []):
                with self.assertRaisesRegex(Invalid, "output_limit"):
                    c._run(["shell", "sh -s"], limit=100)
            (Path(t) / "STOP").touch()
            with self.assertRaisesRegex(Invalid, "operator_abort"):
                c.execute(["shell", "sh -s"])
            c.cleaning = True
            with self.process('print("CLEAN")', []):
                self.assertEqual(c.execute(["shell", "sh -s"]), "CLEAN\n")

    def test_empty_perfetto_is_missing_and_never_calls_old_cpu(self):
        with tempfile.TemporaryDirectory() as t:
            c = self.client(t)
            with patch.object(c, "_run", return_value=b"") as p:
                self.assertIsNone(c.pressure()["stall_percent"])
                argv, config = p.call_args.args
                self.assertEqual(argv[:2], ["shell", "-T"])
                self.assertEqual(config, psi.CONFIG)
                self.assertIn('"$(id -u)" = 2000', argv[2])
            with self.assertRaisesRegex(Invalid, "uid_cpu_not_collected"):
                c.cpu()

    def test_perfetto_failures_downgrade_only_psi_not_abort_or_deadline(self):
        with tempfile.TemporaryDirectory() as t:
            c = self.client(t)
            with patch.object(c, "_run", side_effect=Invalid("device_action_failed")):
                self.assertEqual(c.pressure()["status"], "missing")
            for reason in ("operator_abort", "hard_deadline"):
                with patch.object(c, "_run", side_effect=Invalid(reason)), self.assertRaisesRegex(Invalid, reason):
                    c.pressure()

    def test_bridge_push_failure_cleans_only_owned_token_path(self):
        with tempfile.TemporaryDirectory() as t:
            c, seen = self.client(t), []
            def execute(argv, *args, **kwargs):
                seen.append(argv)
                if argv[0] == "push":
                    raise Invalid("device_action_failed")
                return ""
            with patch.object(c, "execute", side_effect=execute):
                with self.assertRaisesRegex(Invalid, "device_action_failed"):
                    c.upload("A-observe")
            self.assertEqual(c.state["bridges"], [])
            self.assertIn('test "$(cat "$B/owner")"', seen[-1][-1])
            self.assertNotIn("rm -rf", seen[-1][-1])
            self.assertIn("engfeyn-psi-" + "a" * 24 + "-A-observe", seen[-1][-1])

    def test_original_identity_and_owned_run_as_gates_retained(self):
        self.assertIs(transport.Client.identity, ready.Client.identity)
        self.assertIs(transport.Client.script, ready.Client.script)
        text = (ready.HERE / "device.sh").read_text()
        for gate in ('[ "$(id -u)" = 2000 ]', "fail shared_uid", 'readlink "/proc/$p/exe"', 'starttime "$p"'):
            self.assertIn(gate, text)


class Fake(old.Fake):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.kernel_calls = 0
    def pressure(self):
        self.clock.sleep(12)
        if self.fault == "psi_missing":
            return psi.missing("empty_trace")
        return psi.decode(trace(stall=30_000_000 if self.fault == "pressure" else 0))
    def cpu(self):
        raise AssertionError("old broad CPU/pressure collector called")
    def meta(self):
        r = super().meta()
        if self.fault == "thermal" and self.running:
            r["thermal"] = 3
        return r
    def host(self, arm, index):
        super().host(arm, index)
        if self.fault == "abort":
            (Path(self.args.out) / "STOP").touch()
    def kernel(self, arm, index):
        self.kernel_calls += 1
        super().kernel(arm, index)
    def pulse(self, arm, index):
        if self.fault == "empty":
            raise Invalid("no_complete_frame")
        return super().pulse(arm, index)
    def coverage(self, arm, index):
        return old.coverage(old.probe(arm, number=0 if self.fault == "no_main" else 16), arm)


class LifecycleTests(unittest.TestCase):
    def sample(self, root, fault=None, allow=True):
        args = SimpleNamespace(out=str(root / "run"), serial="synthetic-only", session="synthetic-only",
            official_apk_sha=ready.APK, deadline=900, topic="3047", mode="coverage", order="ABBA",
            minimum_fok=16, max_thermal=2, max_late=2, max_pre_memory_full_pct=3,
            allow_missing_psi_for_coverage=allow)
        clock = old.Clock()
        s = collect.Sampler(args, client_class=lambda a, st: Fake(a, st, clock, fault),
                            clock=clock, sleep=clock.sleep)
        with patch.object(ready, "verify_local"):
            code = s.collect()
        return code, s, json.loads((root / "run/summary.json").read_text())

    def test_missing_psi_is_explicit_opt_in_coverage_only(self):
        for allow in (False, True):
            with tempfile.TemporaryDirectory() as t:
                code, s, summary = self.sample(Path(t), "psi_missing", allow)
                self.assertEqual(code, 0 if allow else 2)
                self.assertFalse(summary["formal_performance_evidence"])
                self.assertIsNone(summary["cpu_ms"])
                self.assertEqual(summary["evidence_class"], "coverage_only")
                self.assertTrue(summary["stage_removed"])
                if allow:
                    r = json.loads(next((Path(t) / "run").glob("trial-*.json")).read_text())
                    self.assertIsNone(r["psi_preflight"]["delta_ns"])
                else:
                    self.assertEqual(s.client.host_calls, 0)

    def test_high_pressure_stops_before_start_even_with_opt_in(self):
        with tempfile.TemporaryDirectory() as t:
            code, s, summary = self.sample(Path(t), "pressure")
            self.assertEqual(code, 2)
            self.assertEqual(s.client.host_calls, 0)
            self.assertEqual(summary["reason"], "pre_memory_pressure_measured_window")

    def test_full_observation_count_retains_home_and_inventory_checks(self):
        with tempfile.TemporaryDirectory() as t:
            code, s, summary = self.sample(Path(t))
            self.assertEqual(code, 0)
            self.assertEqual(summary["completed_trials"], 4)
            for file in (Path(t) / "run").glob("trial-*.json"):
                r = json.loads(file.read_text())
                self.assertEqual(len(r["frames"]), 12)
                self.assertEqual(r["coverage"]["status"], "confirmed_sampled")
                self.assertFalse(r["formal_performance_evidence"])
                self.assertIsNone(r["cpu_ms"])

    def test_focus_thermal_stale_deadline_and_foreign_abort(self):
        for fault in ("focus", "thermal", "stale", "deadline", "foreign"):
            with tempfile.TemporaryDirectory() as t:
                code, s, summary = self.sample(Path(t), fault)
                self.assertEqual(code, 2, fault)
                self.assertTrue(summary["stage_removed"], fault)
                self.assertEqual(s.client.stop_calls, 1)
                self.assertEqual(summary["completed_trials"], 0)

    def test_no_main_sample_and_empty_frame_keep_gaps_then_clean(self):
        for fault in ("empty", "no_main"):
            with tempfile.TemporaryDirectory() as t:
                code, s, summary = self.sample(Path(t), fault)
                self.assertEqual(code, 2)
                gaps = [json.loads(x) for x in (Path(t) / "run/frames-00.jsonl").read_text().splitlines()]
                self.assertEqual(gaps[-1]["type"], "gap")
                self.assertEqual(gaps[-1]["no_complete_frame"], fault == "empty")
                self.assertTrue(summary["stage_removed"])

    def test_stop_between_host_and_kernel_and_cleanup_failure(self):
        for fault in ("abort", "cleanup"):
            with tempfile.TemporaryDirectory() as t:
                code, s, summary = self.sample(Path(t), fault)
                self.assertEqual(code, 2)
                if fault == "abort":
                    self.assertEqual(s.client.kernel_calls, 0)
                    self.assertEqual(s.client.attach_calls, 0)
                else:
                    self.assertFalse(summary["stage_removed"])
                    self.assertIsNotNone(s.state["active"])

    def test_raw_cli_is_absent_and_import_never_connects(self):
        with patch.object(transport.subprocess, "Popen", side_effect=AssertionError("device call")):
            with self.assertRaises(SystemExit):
                collect.main(["collect", "--mode", "raw"])


if __name__ == "__main__":
    unittest.main()
