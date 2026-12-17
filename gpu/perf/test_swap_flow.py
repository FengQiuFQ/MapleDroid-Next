# SPDX-License-Identifier: GPL-3.0-or-later
import unittest

from swap_flow import report

# Synthetic schema fixtures, not device measurements. All stamps are MONOTONIC ns.
SESSION = "gpu-host: flow-session 1 99 100"
SWAP = "gpu-host: swapflow 200 150 8 20 2 21 3 300 400 500 800 900 1000 77 5"
PRESENT = "gpu-host: presentflow 77 4 8 19 6"
HOST = [SESSION, SWAP, PRESENT]
TRACE = ["450 9 r0take 6 77 34359738368", "750 9 r0post 1229210448 77 0"]


class SwapFlowTest(unittest.TestCase):
    def test_phases_and_exact_receipt(self):
        s = report(HOST, TRACE)["swaps"][0]
        self.assertEqual(s["control"], "taken")
        self.assertEqual(s["serial"], 19)
        self.assertEqual(s["idcp_ns"], 750)
        self.assertEqual(s["ms"]["wait"], 0.0001)
        self.assertEqual(s["ms"]["post"], 0.0001)
        self.assertEqual(s["ms"]["copy_wait"], 0.0003)
        self.assertEqual(s["ms"]["after_copy"], 0.0001)

    def test_worker_may_take_before_post_returns(self):
        self.assertEqual(report(HOST, TRACE)["swaps"][0]["control"], "taken")

    def test_missing_or_mixed_sessions(self):
        for host in ([], HOST[1:], HOST + [SESSION], [SESSION.replace("1 99", "2 99"), *HOST[1:]]):
            with self.subTest(host=host), self.assertRaises(ValueError):
                report(host, TRACE)

    def test_no_nearest_sequence_or_surface_join(self):
        for trace in ([], TRACE[:1], [TRACE[0].replace("77", "78"), TRACE[1]],
                      [TRACE[0].replace("34359738368", "38654705664"), TRACE[1]],
                      [TRACE[0].replace("450", "350"), TRACE[1]],
                      [TRACE[0], TRACE[1].replace("750", "850")]):
            with self.subTest(trace=trace):
                self.assertEqual(report(HOST, trace)["swaps"][0]["control"], "unresolved")

    def test_duplicate_keys_are_unresolved(self):
        for host, trace in ((HOST + [SWAP], TRACE), (HOST + [PRESENT], TRACE),
                            (HOST, TRACE + TRACE[:1]), (HOST, TRACE + TRACE[1:])):
            with self.subTest(host=host, trace=trace):
                self.assertTrue(all(s["control"] == "unresolved" for s in report(host, trace)["swaps"]))

    def test_wait_failure_keeps_present_unknown(self):
        swap = "gpu-host: swapflow 200 150 8 20 2 21 3 300 0 0 0 0 1000 0 1"
        s = report([SESSION, swap], [])["swaps"][0]
        self.assertEqual(s["control"], "not_posted")
        self.assertIsNone(s["ms"]["copy_wait"])

    def test_decline_and_timeout_do_not_require_copy_receipt(self):
        for result in (2, 3):
            swap = SWAP.replace("800 900", "800 0").replace("77 5", f"77 {result}")
            s = report([SESSION, swap, PRESENT], TRACE[:1])["swaps"][0]
            self.assertEqual(s["control"], "taken")
            self.assertIsNone(s["idcp_ns"])

    def test_failed_release_still_has_copy_receipt(self):
        self.assertEqual(report([SESSION, SWAP[:-1] + "4", PRESENT], TRACE)["swaps"][0]["control"], "taken")

    def test_candidates_require_exact_fences_serial_and_generation(self):
        # Second independent request, not a duplicate log line.
        other = SWAP.replace("200 150", "1200 1150").replace("300 400 500 800 900 1000 77", "1300 1400 1500 1800 1900 2000 78")
        present = PRESENT.replace("77 4", "78 5")
        trace = TRACE + ["1450 9 r0take 6 78 34359738368", "1750 9 r0post 1229210448 78 0"]
        self.assertEqual(report(HOST + [other, present], trace)["repeated_request_candidates"], [[77, 78]])
        for p in (present.replace("19 6", "0 6"), present.replace("19 6", "20 6"), present.replace("19 6", "19 7")):
            self.assertFalse(report(HOST + [other, p], trace)["repeated_request_candidates"])
        self.assertFalse(report(HOST + [other.replace("20 2", "20 4"), present], trace)["repeated_request_candidates"])

    def test_malformed_and_reversed_boundaries(self):
        for bad in (SWAP + " 0", SWAP.replace("300 400", "600 400"), SWAP.replace("800 900", "800 0"),
                    SWAP.replace("200 150", "-1 150"), SWAP.replace("77 5", "0 5"), SWAP[:-1] + "6"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                report([SESSION, bad, PRESENT], TRACE)


if __name__ == "__main__":
    unittest.main()
