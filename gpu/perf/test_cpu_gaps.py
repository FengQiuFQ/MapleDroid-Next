# SPDX-License-Identifier: GPL-3.0-or-later

import sqlite3
import unittest
from pathlib import Path

QUERY = Path(__file__).with_name("cpu-gaps.sql").read_text()
FIXTURE = """
CREATE TABLE actual_frame_timeline_slice(
  layer_name TEXT, display_frame_token INTEGER, surface_frame_token INTEGER,
  ts INTEGER, dur INTEGER, present_type TEXT
);
CREATE TABLE thread(utid INTEGER, tid INTEGER, name TEXT);
CREATE TABLE thread_state(utid INTEGER, ts INTEGER, dur INTEGER, state TEXT);
INSERT INTO actual_frame_timeline_slice VALUES
  ('iDroid panel#1', 1, 8, 1000000, 3000000, 'On-time Present'),
  (NULL, 1, NULL, 5000000, 5000000, 'On-time Present'),
  ('iDroid panel#1', 2, 9, 15000000, 3000000, 'Dropped Frame'),
  (NULL, 2, NULL, 18000000, 2000000, 'On-time Present'),
  ('iDroid panel#1', 3, 10, 30000000, 4000000, 'Late Present'),
  ('iDroid panel#1', 3, 11, 30000000, 6000000, 'Late Present'),
  (NULL, 3, NULL, 35000000, 5000000, 'Late Present'),
  ('iDroid panel#2', 4, 12, 60000000, 4000000, 'On-time Present'),
  (NULL, 4, NULL, 62000000, 8000000, 'On-time Present');
INSERT INTO thread VALUES (1, 12, 'panel-link-out'), (2, 13, 'm2v-submit-0'), (3, 14, 'other');
INSERT INTO thread_state VALUES
  (1, 0, 13000000, 'Running'), (1, 13000000, 6000000, 'R'),
  (1, 19000000, 1000000, 'R+'), (1, 20000000, 60000000, 'S'),
  (2, 20000000, 4000000, 'D'), (2, 24000000, -1, 'Running'),
  (3, 0, 80000000, 'Running');
"""


class CpuGapTest(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript(FIXTURE)

    def test_clipped_states_and_partial_coverage(self):
        self.assertEqual(self.db.execute(QUERY).fetchall(), [
            ("iDroid panel#1", 10000000, 30, 12, "panel-link-out", 3, 7, 20, 30, 6),
            ("iDroid panel#1", 10000000, 30, 13, "m2v-submit-0", 0, 0, 4, 4, 0),
        ])

    def test_dropped_display_and_unpaired_surfaces(self):
        self.db.execute("UPDATE actual_frame_timeline_slice SET present_type='Dropped Frame' "
                        "WHERE display_frame_token=3 AND surface_frame_token IS NULL")
        self.assertEqual(self.db.execute(QUERY).fetchall(), [])
        self.db.execute("DELETE FROM actual_frame_timeline_slice WHERE surface_frame_token IS NULL")
        self.assertEqual(self.db.execute(QUERY).fetchall(), [])
