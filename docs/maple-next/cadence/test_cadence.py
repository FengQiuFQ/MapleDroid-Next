# SPDX-License-Identifier: GPL-3.0-or-later
import io
import math
import unittest

from cadence import motion, summarize


def csv_rows(*rows):
    return io.StringIO("\n".join(",".join(map(str, row)) for row in rows))


class CadenceTest(unittest.TestCase):
    def test_holds_require_matching_directions(self):
        steps = [0, -0.45, 0, 0.44, -2, 0, 2, 0]
        self.assertEqual(motion(steps), dict(held=2, jumps=0, scored=0, mae_pct=None))

    def test_signed_ratio_and_strict_jump_threshold(self):
        for sign in (1, -1):
            for center, jumps in ((1.5, 0), (2, 1)):
                steps = [1] * 5 + [center] + [1] * 4 + [2 - center]
                result = motion([sign * x for x in steps])
                self.assertEqual(result["scored"], 1)
                self.assertEqual(result["jumps"], jumps)
                self.assertEqual(result["mae_pct"], (center - 1) * 100)

    def test_missing_step_breaks_holds_and_windows(self):
        self.assertEqual(motion([2, 0, math.nan, 0, 2])["held"], 0)
        result = summarize(csv_rows([2] * 29 + [math.nan] + [2] * 30))
        self.assertEqual(result, dict(slots=60, unknown=1, held=0, jumps=0, scored=39, mae_pct=0))

    def test_rows_are_independent_and_weighted(self):
        sparse = [1] * 5 + [3] + [1] * 5 + [math.nan] * 49
        result = summarize(csv_rows([-2] * 60, sparse, [0] * 60))
        self.assertEqual(result["scored"], 51)
        self.assertEqual(result["mae_pct"], 3.017)

    def test_no_valid_centers(self):
        result = summarize(csv_rows([0.3] * 60))
        self.assertEqual(result["scored"], 0)
        self.assertIsNone(result["mae_pct"])

    def test_invalid_input(self):
        for row in ([], [1] * 59, [1] * 61, [0] * 59 + [""], ["bad"] * 60, [math.inf] * 60):
            with self.assertRaises(ValueError):
                summarize(csv_rows(row))


if __name__ == "__main__":
    unittest.main()
