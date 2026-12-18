# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions only: fake transports and a modeled lifecycle, never a phone."""
import copy
import json
from pathlib import Path
import subprocess
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import analyze
from protocol import Invalid, coverage, cpu_delta, cpu_frame, pulse_frame
import sampler


CPU = ("begin_boottime_ms 100\nsource cgroup_v2\ninode 22\nusage_usec 1000000\n"
       "memory_psi_full_avg10 0.20\nuid_processes 12\nend_boottime_ms 101\n")


def probe(arm="3047-observe", number=16):
    shortcut = int(arm == "3047-observe")
    lines = [f"engfeyn.fok v=1 seq={1 + i * 64} fok=1 metadata=1 eligible=1 shortcut={shortcut} fallback={1-shortcut} cpu_ns=100 wall_ns=200 resolve_cpu_ns=50 resolve_wall_ns=90 query_cpu_ns=0" for i in range(number)]
    return "\n".join([*lines, f"COVERAGE {number} 0 0"]) + "\n"


class Clock:
    now = 0.0
    def __call__(self): return self.now
    def sleep(self, amount): self.now += amount


class Fake:
    def __init__(self, args, state, clock, fault=None):
        self.args, self.state, self.clock, self.fault = args, state, clock, fault
        self.deadline = clock() + args.deadline
        self.running = False
        self.stop_calls = self.host_calls = self.attach_calls = self.finish_calls = 0
    def identity(self): return {"uid": 10691, "libdir": "/data/app/test/dev.idroid.panel-test/lib/arm64"}
    def idle(self):
        if self.running: raise Invalid("uid_busy")
    def meta(self):
        return {"begin_ms": 1, "end_ms": 2, "thermal": 2,
                "focus": "other" if self.fault == "focus" and self.running else "app" if self.running else "launcher"}
    def init(self): pass
    def upload(self, arm): pass
    def config(self): return {"libgpuhost.so": "a" * 64, "libidroidrelay.so": "b" * 64}
    def host(self, arm, index): self.host_calls += 1
    def kernel(self, arm, index):
        self.running = True
        if self.fault == "start": raise Invalid("kernel_ack")
        if self.fault == "deadline": self.deadline = self.clock() + 0.1
    def attach(self, arm, index): self.attach_calls += 1
    def pulse(self, arm, index):
        return {"begin_ms": 1, "end_ms": 2, "fresh_home": self.fault != "stale", "kernels": 145}
    def inventory(self, arm, index): return 146 if self.fault == "foreign" else 145
    def cpu(self):
        if self.fault == "cpu_missing": return {"source": "missing", "memory_psi_full_avg10": 0.2}
        r = cpu_frame(CPU)
        r["begin_boottime_ms"] += int(self.clock() * 1000)
        r["end_boottime_ms"] += int(self.clock() * 1000)
        r["usage_usec"] += int(self.clock() * 100000)
        return r
    def coverage(self, arm, index): return coverage(probe(arm), arm)
    def stop(self, arm, index):
        self.stop_calls += 1
        if self.fault == "cleanup": raise Invalid("cleanup_not_idle")
        self.running = False
    def finish(self): self.finish_calls += 1


class ProtocolTests(unittest.TestCase):
    def test_complete_cpu_units_and_scope(self):
        a = cpu_frame(CPU)
        b = dict(a, begin_boottime_ms=201, end_boottime_ms=202, usage_usec=1123000)
        self.assertEqual(cpu_delta(a, b), 123)
        a.update(source="cpuacct_v1", usage_nsec=1000000)
        b.update(source="cpuacct_v1", usage_nsec=2500000)
        self.assertEqual(cpu_delta(a, b), 1.5)
    def test_no_half_line(self):
        with self.assertRaisesRegex(Invalid, "partial_line"): cpu_frame(CPU.rstrip())
    def test_no_zero_for_missing_cpu(self):
        with self.assertRaisesRegex(Invalid, "cpu_missing"): cpu_delta({"source": "missing"}, {"source": "missing"})
    def test_epoch_and_counter_regression(self):
        a = cpu_frame(CPU)
        b = dict(a, begin_boottime_ms=201, end_boottime_ms=202, inode=23)
        with self.assertRaisesRegex(Invalid, "cgroup_changed"): cpu_delta(a, b)
        b.update(inode=22, usage_usec=0)
        with self.assertRaisesRegex(Invalid, "regressed"): cpu_delta(a, b)
    def test_raw_has_unknown_coverage(self):
        self.assertIsNone(coverage("", "3054")["exact_call_count"])
        with self.assertRaisesRegex(Invalid, "raw_arm"): coverage(probe(), "3047")
    def test_actual_sampled_coverage(self):
        r = coverage(probe(), "3047-observe")
        self.assertEqual(r["status"], "confirmed_sampled")
        self.assertEqual(r["sampled"]["shortcut"], 16)
        self.assertIsNone(r["exact_call_count"])
        self.assertEqual(coverage(probe("A-observe"), "A-observe")["sampled"]["fallback"], 16)
    def test_empty_or_too_short_sample_is_not_unused_path(self):
        for text in ("COVERAGE 0 0 0\n", probe(number=1)):
            self.assertEqual(coverage(text, "3047-observe")["status"], "insufficient_sampled_evidence")
    def test_reject_bad_capped_and_wrong_arm_probes(self):
        for text in (probe().replace("COVERAGE 16 0 0", "COVERAGE 16 1 0"),
                     probe().replace("COVERAGE 16 0 0", "COVERAGE 16 0 4"),
                     probe().replace("shortcut=1", "shortcut=0")):
            with self.assertRaises(Invalid): coverage(text, "3047-observe")
        with self.assertRaises(Invalid): coverage(probe(), "A-observe")
    def test_stale_or_incomplete_pulse(self):
        self.assertFalse(pulse_frame("B 1\nREADY 0\nKERNELS 145\nE 2\n")["fresh_home"])
        with self.assertRaises(Invalid): pulse_frame("B 1\nREADY 1\nKERNELS 0\nE 2\n")
    def test_schedule_and_unsafe_session(self):
        self.assertEqual(sampler.schedule("3054", "raw", "ABBA"), ["A", "A", "A", "3054", "3054", "A"])
        with self.assertRaises(Invalid): sampler.schedule("3054", "coverage", "ABBA")
        with self.assertRaises(Invalid): sampler.validate_session("../../someone")


class LifecycleTests(unittest.TestCase):
    def sample(self, root, fault=None, mode="raw"):
        args = SimpleNamespace(out=str(root / "run"), serial="synthetic-only", session="test-run",
                               official_apk_sha=sampler.APK, topic="3047", mode=mode, order="ABBA",
                               seconds=30, interval=5, max_thermal=2, max_pre_psi=3, max_late=2,
                               minimum_fok=16, deadline=900)
        clock = Clock()
        def factory(a, s): return Fake(a, s, clock, fault)
        sample = sampler.Sampler(args, factory, clock, clock.sleep)
        with patch.object(sampler, "verify_local"):
            code = sample.collect()
        return sample, code
    def test_raw_end_to_end_modeled_workload_and_cleanup(self):
        with tempfile.TemporaryDirectory() as d:
            sample, code = self.sample(Path(d))
            self.assertEqual(code, 0)
            self.assertEqual(sample.client.stop_calls, 6)
            self.assertEqual(sample.client.finish_calls, 1)
            r = analyze.analyze_directory(sample.out)
            self.assertTrue(r["accepted"])
            self.assertEqual(r["A_minus_B_ms"], 0)
            self.assertFalse(r["signal_exceeds_local_AA_difference"])
    def test_observers_do_not_become_cpu_benefit(self):
        with tempfile.TemporaryDirectory() as d:
            sample, code = self.sample(Path(d), mode="coverage")
            self.assertEqual(code, 0)
            r = analyze.analyze_directory(sample.out)
            self.assertTrue(r["accepted"])
            self.assertFalse(r["cpu_used_as_performance_evidence"])
    def test_timeout_focus_stale_marker_and_missing_cpu_abort_and_stop(self):
        for reason in ("start", "deadline", "focus", "stale", "cpu_missing", "foreign"):
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as d:
                sample, code = self.sample(Path(d), reason)
                self.assertEqual(code, 2)
                self.assertEqual(sample.client.host_calls, 1)
                self.assertEqual(sample.client.stop_calls, 1)
                self.assertTrue(sample.cleaned)
                self.assertFalse(analyze.analyze_directory(sample.out)["accepted"])
                if reason in ("start", "deadline", "focus", "cpu_missing"):
                    rows = (sample.out / "frames-00.jsonl").read_text().splitlines()
                    self.assertTrue(json.loads(rows[-1])["no_complete_frame"])
    def test_failed_cleanup_prevents_next_trial_and_stage_removal(self):
        with tempfile.TemporaryDirectory() as d:
            sample, code = self.sample(Path(d), "cleanup")
            self.assertEqual(code, 2)
            self.assertEqual(sample.client.host_calls, 1)
            self.assertEqual(sample.client.finish_calls, 0)
            self.assertIsNotNone(sample.state["active"])
            self.assertFalse(sample.cleaned)
    def test_operator_stop_is_local_and_aborts_before_next_trial(self):
        with tempfile.TemporaryDirectory() as d:
            sample, _ = self.sample(Path(d))
            (sample.out / "STOP").touch()
            with self.assertRaisesRegex(Invalid, "operator_abort"): sample.check()
    def test_analysis_rejects_work_count_and_pressure_changes(self):
        with tempfile.TemporaryDirectory() as d:
            sample, _ = self.sample(Path(d))
            paths = sorted(sample.out.glob("trial-*.json"))
            row = json.loads(paths[3].read_text())
            row["frames"][-1]["pulse"]["kernels"] = 146
            sampler.dump(paths[3], row)
            self.assertFalse(analyze.analyze_directory(sample.out)["accepted"])
    def test_abort_after_host_prevents_kernel_and_attachment(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            def host(fake, arm, index):
                fake.host_calls += 1
                (root / "run" / "STOP").touch()
            with patch.object(Fake, "host", host):
                sample, code = self.sample(root)
            self.assertEqual(code, 2)
            self.assertEqual(sample.client.attach_calls, 0)
            self.assertTrue(sample.cleaned)


class TransportTests(unittest.TestCase):
    def test_silent_half_line_and_inherited_pipe_have_hard_deadline(self):
        bodies = ["import time; time.sleep(10)",
                  "import sys,time;sys.stdout.write('B 1');sys.stdout.flush();time.sleep(10)",
                  "import subprocess,sys;subprocess.Popen([sys.executable,'-c','import time;time.sleep(1)'])"]
        for body in bodies:
            with self.subTest(body=body), tempfile.TemporaryDirectory() as d:
                path = Path(d) / "fake-adb"
                path.write_text("#!/usr/bin/env python3\n" + body + "\n")
                path.chmod(0o700)
                client = sampler.Client(SimpleNamespace(adb=str(path), serial="fixture", deadline=5), {})
                began = time.monotonic()
                with self.assertRaisesRegex(Invalid, "adb_timeout"): client.execute(["ignored"], timeout=0.15)
                self.assertLess(time.monotonic() - began, 1.5)
    def test_shell_syntax_only(self):
        for file in ("device.sh", "cpu-boundary.sh"):
            subprocess.run(["sh", "-n", str(sampler.HERE / file)], check=True, capture_output=True)
    def test_no_blind_force_stop_or_uid_kill(self):
        text = (sampler.HERE / "device.sh").read_text()
        self.assertNotIn("am force-stop", text)
        self.assertNotIn("killall", text)
        self.assertNotIn("pkill", text)
        self.assertIn('readlink "/proc/$p/exe"', text)
        self.assertIn('starttime "$p"', text)


if __name__ == "__main__":
    unittest.main()
