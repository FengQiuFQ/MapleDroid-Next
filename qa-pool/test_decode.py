# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from decode import decode, LONG, UNIT


def row(t, seq, tag, a=0, b=0, c=0, *, aid=1, pool=1, size=LONG, worker=2):
    return f'{t} {worker} vr{tag} {seq} {pool} {aid} {size} {a} {b} {c}\n'


class Test(unittest.TestCase):
    def test_epochs(self):
        rows = [row(40, 1, 'hit', 10, LONG, 12), row(10, 2, 'idle', 1, 0, 11),
                row(50, 3, 'idle', 2, 0, 12), row(90, 4, 'out', 50, 1024, 0),
                row(100, 5, 'free', 24, 98), row(101, 6, 'make', 1, aid=2),
                row(130, 7, 'make', 1, aid=3), row(131, 8, 'make', 1, aid=4, pool=2),
                row(135, 9, 'make', 1, aid=5, size=UNIT)]
        result = decode(rows)['records']
        self.assertEqual(result[1]['idle_ns'], 30)
        self.assertEqual(result[3]['idle_ns'], 40)
        self.assertEqual(result[4]['pacing_ns'], 2)
        self.assertEqual([r.get('prior_free_gap_ns') for r in result[5:]], [None, 6, None, None])

    def test_concurrent_free_intervals(self):
        # The allocation returns before the first free is logged. Two overlapping
        # frees cover [105, 125), not 30 ns. Other sizes and pools never count.
        rows = [row(90, 1, 'make', 1), row(100, 2, 'alloc', 30, LONG),
                row(105, 3, 'free', 15, 99, aid=2), row(110, 4, 'free', 15, 90, aid=3),
                row(100, 5, 'free', 40, 80, aid=4, pool=2),
                row(100, 6, 'free', 40, 80, aid=5, size=UNIT)]
        alloc, = [r for r in decode(rows)['records'] if r['event'] == 'vralloc']
        self.assertEqual(alloc['since_make_ns'], 10)
        self.assertEqual(alloc['same_size_free_overlap_ns'], 20)

    def test_pressure(self):
        rows = ['1 2 r0job 519 123 456\n', row(2, 1, 'make', 1),
                row(4, 2, 'alloc', 6, LONG, 1), row(12, 3, 'short', 30, 40, 1),
                row(42, 4, 'alloc', 13, LONG), '60 2 r0jobdone 123\n']
        result = decode(rows)['records']
        self.assertEqual([result[1]['failed'], result[2]['cleanup_ns'], result[2]['wait_ns'],
                          result[3]['job']], [1, 18, 10, 123])
        rows[0] = '1 3 r0job 519 123 456\n'
        self.assertIsNone(decode(rows)['records'][3]['job'])

    def test_damaged(self):
        for rows in [[], [row(2, 2, 'make')], [row(2, 1, 'make').strip()],
                     [row(2, 1, 'idle', 1, 0, 3), row(6, 2, 'hit', 1, LONG, 6)],
                     [row(2, 1, 'idle', 1, 1, 3), row(6, 2, 'hit', 2, LONG, 6)]]:
            with self.assertRaises(ValueError):
                decode(rows)
        self.assertEqual(decode([row(20, 1, 'out', 4, 1, 1)])['unpaired_removal'], 1)
        self.assertIsNone(decode([row(20, 1, 'hit', 4, UNIT, 4)])['records'][0]['idle_ns'])
