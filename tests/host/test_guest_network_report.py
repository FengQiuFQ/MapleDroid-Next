# SPDX-License-Identifier: GPL-3.0-or-later
"""Check failure reporting with synthetic output, without a device or firmware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

RUNNER = Path(__file__).resolve().parents[2] / "scripts/test-guest.sh"


class NetworkReport(unittest.TestCase):
    def test_full_run_requires_host_success(self):
        with tempfile.TemporaryDirectory() as folder:
            scripts = Path(folder) / "scripts"
            scripts.mkdir()
            (scripts / RUNNER.name).write_bytes(RUNNER.read_text().encode())
            guest = scripts / "run.sh"
            guest.write_bytes(b"#!/bin/sh\necho done\n")
            guest.chmod(0o755)
            host = scripts / "test-host.sh"
            for tail, status in (("exit 7", 1), ("echo FAILED", 1), ("echo done", 0)):
                with self.subTest(tail=tail):
                    host.write_bytes(f"#!/bin/sh\necho done\n{tail}\n".encode())
                    host.chmod(0o755)
                    p = subprocess.run(["sh", "scripts/test-guest.sh"], cwd=folder,
                                       text=True, stdout=subprocess.PIPE)
                    self.assertEqual(p.returncode, status)
                    self.assertEqual(p.stdout.splitlines()[-1],
                                     ("FAILED  " if status else "ok      ") + "locktest (host)")

    def test_report(self):
        with tempfile.TemporaryDirectory() as folder:
            scripts = Path(folder) / "scripts"
            scripts.mkdir()
            (scripts / RUNNER.name).write_bytes(RUNNER.read_text().encode())
            stub = scripts / "run.sh"
            stub.write_bytes(b"#!/bin/sh\ncat\n")
            stub.chmod(0o755)

            def check(test, output, status, message):
                p = subprocess.run(["sh", "scripts/test-guest.sh", test], cwd=folder,
                                   input=output, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.assertEqual((p.returncode, p.stdout), (status, message))

            noise = "interfaces: private\nnetwork failed: secret\nnetwork failed: listener extra\n"
            markers = "network failed: listener-replay\nnetwork failed: listener\n"
            check("network", noise + markers * 2 + "FAILED\n", 1,
                  "network failed: listener-replay listener\nFAILED  network\n")
            check("network", noise + "done?\n", 1, "FAILED  network\n")
            check("network", noise + "done\n", 0, "ok      network\n")
            check("foundation", markers, 1, "FAILED  foundation\n")


if __name__ == "__main__":
    unittest.main()
