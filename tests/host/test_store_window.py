#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests of the read-only guest service window. No device or host ps."""
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = (Path(__file__).resolve().parents[2] / "scripts/store-window.sh").read_text()
STUBS = """
i=0
id() { echo 10123; }
ps() { read -r ids < "$i/list" || exit 2; echo "$ids"; }
sleep() { i=$((i+1)); }
"""


def process(pid, name, start=4, cpu=0, io=0, state="S", threads=1):
    # /proc/pid/stat: utime is field 14, thread count 20, starttime 22.
    fields = [pid, f"({name})", state, *([0] * 10), cpu, *([0] * 5), threads, 0, start]
    return pid, " ".join(map(str, fields)), io


BOARD = process(39823, "SpringBoard")


def run(snapshots, mode="short", stubs=STUBS, socket_dir=True):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / ("files/root/private/var/run" if socket_dir else "files/root")).mkdir(parents=True)
        for i, (time, roles) in enumerate(snapshots):
            folder = root / str(i)
            folder.mkdir()
            if time is not None:
                (folder / "uptime").write_text(f"{91000 + time}.00 0\n")
            (folder / "list").write_text(" ".join(str(p[0]) for p in roles) + "\n")
            for pid, stat, io in roles:
                proc = folder / str(pid)
                proc.mkdir()
                (proc / "stat").write_text(stat + "\n")
                if io is not None:
                    (proc / "io").write_text(f"rchar: 842013\nsyscr: {io}\nsyscw: 2\n")
        return subprocess.run(["sh", "-s", mode], input=stubs + SCRIPT.replace("/proc/", "$i/"),
                              cwd=root, text=True, capture_output=True, timeout=5)


class StoreWindowTest(unittest.TestCase):
    def test_unreadable_uptime(self):
        dates = STUBS + """
date() {
    case "$i" in
        0) echo 1797299999.980000000 ;;
        1) echo 1797300000.030000000 ;;
        2) echo 1797300011.980000000 ;;
    esac
}
"""
        r = run([(None, [BOARD]), (4, [BOARD]), (8, [BOARD])], stubs=dates)
        self.assertEqual(r.returncode, 0)
        self.assertEqual([s.split()[:2] for s in r.stdout.splitlines()],
                         [["0", "0"], ["5", "5"], ["1200", "1200"]])
        backward = dates.replace("1797300000", "1797299998")
        self.assertEqual(run([(None, [BOARD])] * 3, stubs=backward).returncode, 2)
        self.assertEqual(run([(None, [BOARD])], stubs=STUBS + "date() { return 1; }\n").returncode, 2)
        # Do not combine uptime and wall-clock readings, or turn a literal %N into zero.
        self.assertEqual(run([(0, [BOARD]), (None, [BOARD])], stubs=dates).returncode, 2)
        bad_nsec = dates.replace("980000000", "%N")
        self.assertEqual(run([(None, [BOARD])], stubs=bad_nsec).returncode, 2)

    def test_counters_and_identity(self):
        other = process(39825, "private-name")
        jet = process(39824, "jetpackassetd", state="Z", threads=2)
        busy = process(39824, "jetpackassetd", cpu=9, io=3)
        new = process(39824, "jetpackassetd", start=5)
        app = process(39826, "AppStore", io=None)
        warm = process(39826, "AppStore", cpu=6)
        music = process(39827, "Music")
        r = run([(0, [BOARD, other, jet, app]), (4, [BOARD, busy, warm]),
                 (8, [BOARD, new, warm, music]), (12, [BOARD, warm, music])])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stderr, "")
        self.assertEqual(r.stdout.splitlines(), [
            "0 0 0 67 0 0 0 0", "400 400 0 67 67 66 65 64",
            "800 800 0 71 3 0 3 0", "1200 1200 0 7 7 0 7 0"])

    def test_long_window(self):
        r = run([(0, [BOARD]), (12, [BOARD]), (120, [BOARD])], "long", socket_dir=False)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.splitlines()[-1], "12000 12000 -1 1 1 0 1 0")

    def test_dns_and_catalog_bits(self):
        roles = [BOARD] + [process(40000 + i, name) for i, name in enumerate(
            ["amsaccountsd", "appstored", "itunesstored", "itunescloudd",
             "amsengagementd", "idroid-dns", "mDNSResponder"])]
        r = run([(0, roles), (12, roles)])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.splitlines()[-1], "1200 1200 0 1977 1977 0 1977 0")

    def test_reject_ambiguous_windows(self):
        for roles in [[], [BOARD, process(39824, "SpringBoard")],
                      [process(39823, "SpringBoard", start=5)], [process(39823, "SpringBoard", state="Z")]]:
            self.assertEqual(run([(0, [BOARD]), (12, roles)]).returncode, 2)
        for override in ["id() { echo 0; }\n", "ps() { return 1; }\n"]:
            r = run([(0, [BOARD])], stubs=STUBS + override)
            self.assertEqual((r.returncode, r.stdout), (2, ""))


if __name__ == "__main__":
    unittest.main()
