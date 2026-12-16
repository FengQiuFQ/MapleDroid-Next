# SPDX-License-Identifier: GPL-3.0-or-later
import unittest

from surface_flow import edges, parse

HOST = ["gpu-host: flow 102 9 72 0 u10:8:1",
        "gpu-host: flow 101 30 120 3 c104:22 s102:9 u10:8:0"]
TRACE = ["1 22 cenc 102 9 32", "2 23 cenc 101 30 80"]


def join(host=HOST, trace=TRACE):
    return list(edges(parse(host, trace)[0]))


class SurfaceFlowTest(unittest.TestCase):
    def test_control(self):
        self.assertEqual(join(), [{"producer": (102, 9), "consumer": (101, 30), "serial": 10}])

    def test_commit_is_not_gpu_consumption(self):
        self.assertFalse(join([HOST[0], HOST[1].replace("s102:9", "c102:9")]))

    def test_identity_generation_modes_and_duplicates(self):
        for replacement in ("u11:8:0", "u10:9:0", "u10:8:2", "u10:8:1", "u10:8:0 u10:8:0"):
            with self.subTest(replacement=replacement):
                self.assertFalse(join([HOST[0], HOST[1].replace("u10:8:0", replacement)]))

    def test_missing_unknown_and_duplicate_sessions(self):
        self.assertFalse(join(trace=TRACE[:1]))
        self.assertFalse(join([HOST[0], "gpu-host: flow 101 30 120 ?"]))
        self.assertFalse(join(trace=TRACE + TRACE[:1]))
        self.assertFalse(join(HOST + HOST[:1]))

    def test_length_sequence_and_ambiguous_alias(self):
        self.assertFalse(join(trace=[TRACE[0], TRACE[1].replace("80", "88")]))
        self.assertFalse(join([HOST[0], HOST[1].replace("s102:9", "s102:10")]))
        self.assertFalse(join([HOST[0] + " u14:7:1", HOST[1] + " u14:7:0"]))

    def test_malformed(self):
        for line in ("gpu-host: flow 1", "gpu-host: flow q 1 2 0", HOST[1] + " ubad"):
            with self.assertRaises(ValueError):
                parse([line], TRACE)


if __name__ == "__main__":
    unittest.main()
