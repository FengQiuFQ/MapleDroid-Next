# SPDX-License-Identifier: GPL-3.0-or-later
import unittest

from shade_windows import report, score

MS = 1_000_000


class ShadeWindowsTest(unittest.TestCase):
    def test_repeated_image_and_idle_tail_stay_in_full_window(self):
        samples = [(0, 1), (10 * MS, 2), (20 * MS, 2), (30 * MS, 3), (100 * MS, 3)]
        record = {"run": "controlled", "metadata": {}, "samples": samples,
                  "coverage_ns": [(0, 200 * MS)],
                  "windows_ns": {"full": (0, 100 * MS), "sustained": (0, 40 * MS)}}
        result = report(record)["windows"]
        self.assertEqual(result["full"]["effective_fps"], 20)
        self.assertEqual(result["sustained"]["effective_fps"], 50)
        self.assertEqual(result["full"]["observed_repeats"], 1)
        self.assertEqual(result["full"]["p99_hold_ms"], 70)
        self.assertEqual(result["full"]["holds_over_50ms"], 1)

    def test_gap_is_not_stillness(self):
        result = score([(0, 1), (90 * MS, 2)], [(0, 40 * MS), (60 * MS, 100 * MS)], 0, 100 * MS)
        self.assertEqual(result, {"status": "capture_gap", "effective_fps": None})

    def test_initial_image_and_gap_boundary(self):
        self.assertEqual(score([(10, 1)], [(0, 30)], 0, 20)["status"], "missing_initial_image")
        self.assertEqual(score([(0, 1)], [(0, 10), (20, 40)], 20, 30)["status"], "missing_initial_image")
        self.assertEqual(score([(0, 1)], [(0, 10), (10, 40)], 0, 30)["status"], "complete")

    def test_no_changes(self):
        result = score([(0, 1), (100, 1)], [(0, 200 * MS)], 0, 100 * MS)
        self.assertEqual(result["effective_fps"], 0)
        self.assertEqual(result["max_hold_ms"], 100)

    def test_bad_order_identity_and_coverage(self):
        for samples in ([(0, 1), (0, 2)], [(1, 1), (0, 2)], [(0, None)]):
            with self.assertRaises(ValueError):
                score(samples, [(0, 100)], 0, 100)
        with self.assertRaises(ValueError):
            score([(0, 1)], [(0, 60), (50, 100)], 0, 100)

    def test_sustained_does_not_replace_full_window(self):
        with self.assertRaises(ValueError):
            report({"windows_ns": {"sustained": (0, 10)}})
        with self.assertRaises(ValueError):
            report({"windows_ns": {"full": (0, 10), "sustained": (0, 20)}})


if __name__ == "__main__":
    unittest.main()
