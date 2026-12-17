# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the native guest runner's real exit/skip handling without a guest."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeVerdicts(unittest.TestCase):
    def run_verdict(self, test, status, token="", mode=""):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "scripts").mkdir()
            shutil.copyfile(ROOT / "scripts/test-guest.sh", root / "scripts/test-guest.sh")
            stub = root / "scripts/run.sh"
            stub.write_text("#!/bin/sh\n"
                            'if [ -n "$CASE_MODE" ] && [ "${2:-}" != "$CASE_MODE" ]; then echo done; exit 0; fi\n'
                            'printf "%s\\n" "$CASE_TOKEN"\necho done\nexit "$CASE_STATUS"\n')
            stub.chmod(0o755)
            env = dict(os.environ, IDROID_PREPARE="skip", CASE_MODE=mode,
                       CASE_STATUS=str(status), CASE_TOKEN=token)
            return subprocess.run(["sh", "scripts/test-guest.sh", "--no-host", test],
                                  cwd=root, env=env, text=True, capture_output=True)

    def test_done_requires_zero_exit(self):
        for test in ("ctpublish", "ctwatch", "ctnative"):
            for status in (0, 7, 124):
                with self.subTest(test=test, status=status):
                    result = self.run_verdict(test, status)
                    self.assertEqual(result.returncode == 0, status == 0, result.stdout)

    def test_skip_is_exact_and_only_legacy_radio(self):
        token = "ctnative skip=legacy_radio_selector_absent"
        result = self.run_verdict("ctnative", 77, token, "radio")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("SKIP    ctnative/radio", result.stdout)
        self.assertNotIn("ok      ctnative/radio", result.stdout)
        for test, mode, text in (("ctpublish", "", token), ("ctnative", "info", token),
                                 ("ctnative", "radio", "wrong token")):
            with self.subTest(test=test, mode=mode):
                self.assertNotEqual(self.run_verdict(test, 77, text, mode).returncode, 0)

    def test_activation_marker(self):
        with tempfile.TemporaryDirectory() as folder:
            binary = Path(folder) / "ctactivation"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(ROOT / "tests/host/ctactivationtest.c"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
