# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise install-ipa.sh up to its first adb command, without a device."""

import os
from pathlib import Path
import plistlib
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

INSTALL = Path(__file__).resolve().parents[2] / "scripts/install-ipa.sh"
# Mach-O interface values and layouts from the SDK headers mach/machine.h
# (CPU types), mach-o/fat.h (fat_header, fat_arch) and mach-o/loader.h
# (mach_header_64, load_command and encryption_info_command[_64]).
ARM64 = 0x0100000C
ARM = 12


def thin(cryptid=0, cmd=0x2C):
    command = struct.pack("<6I", cmd, 24, 0, 0, cryptid, 0)
    return struct.pack("<8I", 0xFEEDFACF, ARM64, 0, 2, 1, len(command), 0, 0) + command


def fat(*slices):
    table = struct.pack(">II", 0xCAFEBABE, len(slices))
    offset = 8 + 20 * len(slices)
    for cpu, data in slices:
        table += struct.pack(">5I", cpu, 0, offset, len(data), 0)
        offset += len(data)
    return table + b"".join(data for _, data in slices)


class Preflight(unittest.TestCase):
    def check(self, executable, code, fmt=plistlib.FMT_BINARY, name="Demo", paths=("Demo",), prefix=""):
        with tempfile.TemporaryDirectory() as tmp:
            adb = Path(tmp) / "adb"
            adb.write_text('#!/bin/sh\necho called >&2\nexit 77\n')
            adb.chmod(0o755)
            ipa = Path(tmp) / "Test App.ipa"
            info = dict(CFBundleIdentifier="dev.demo", CFBundleVersion="2", MinimumOSVersion="15")
            if name:
                info["CFBundleExecutable"] = name
            with zipfile.ZipFile(ipa, "w", zipfile.ZIP_DEFLATED) as z:
                if fmt is not None:
                    z.writestr(prefix + "Payload/Demo.app/Info.plist", plistlib.dumps(info, fmt=fmt))
                if executable is not None:
                    for path in paths:
                        z.writestr("Payload/Demo.app/" + path, executable)
            env = dict(os.environ, PATH=tmp + os.pathsep + os.environ["PATH"], ANDROID_SERIAL="")
            result = subprocess.run(["bash", INSTALL, ipa], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, code, result.stderr)
            self.assertNotIn("Traceback", result.stderr)
            if code == 77:
                self.assertIn("preflight: dev.demo 2 [arm64] minos=15 cryptid=0", result.stderr)
                self.assertIn("called", result.stderr)
            else:
                self.assertNotIn("called", result.stderr)

    def test_valid(self):
        self.check(thin(), 77)
        self.check(fat((ARM, bytes(28)), (ARM64, thin())), 77, plistlib.FMT_XML)

    def test_encrypted(self):
        self.check(thin(1), 2)
        self.check(thin(1, 0x21), 2)
        self.check(fat((ARM64, thin()), (ARM64, thin(1))), 2)

    def test_member_paths(self):
        self.check(thin(), 77, prefix="././")
        self.check(thin(), 1, prefix="../")
        self.check(thin(), 77, paths=("./Demo",))
        self.check(thin(), 1, paths=("Demo", "./Demo"))
        self.check(thin(), 1, paths=("../Demo",))

    def test_staged_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            ipa = Path(tmp) / "Demo.ipa"
            root = "././Payload/Demo.app/"
            info = dict(CFBundleIdentifier="dev.demo", CFBundleExecutable="Demo")
            with zipfile.ZipFile(ipa, "w") as z:
                z.writestr("./Payload/._Demo.app", b"metadata")
                z.writestr(root + "._Demo", b"metadata")
                z.writestr(root + "Info.plist", plistlib.dumps(info))
                z.writestr(root + "Demo", thin())
            cmd = [sys.executable, INSTALL.with_name("ipa-preflight.py"), ipa]
            result = subprocess.run([*cmd, "--extract", tmp], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), "Demo.app")
            payload = Path(tmp) / "Payload"
            self.assertEqual([p.name for p in payload.iterdir()], ["Demo.app"])
            self.assertEqual({p.name for p in (payload / "Demo.app").iterdir()}, {"Info.plist", "Demo"})
            self.assertEqual((payload / "Demo.app/Demo").read_bytes(), thin())

    def test_directory_link_is_not_a_staging_path(self):
        for reverse in (False, True):
            with self.subTest(reverse=reverse), tempfile.TemporaryDirectory() as tmp:
                ipa = Path(tmp) / "Demo.ipa"
                root = "Payload/Demo.app/"
                info = dict(CFBundleIdentifier="dev.demo", CFBundleExecutable="Demo")
                link = zipfile.ZipInfo("./" + root + "Resources")
                link.external_attr = (stat.S_IFLNK | 0o777) << 16
                pair = [(link, "."), (root + "Resources/note", b"note")]
                with zipfile.ZipFile(ipa, "w") as z:
                    z.writestr(root + "Info.plist", plistlib.dumps(info))
                    z.writestr(root + "Demo", thin())
                    for name, value in reversed(pair) if reverse else pair:
                        z.writestr(name, value)
                cmd = [sys.executable, INSTALL.with_name("ipa-preflight.py"), ipa]
                result = subprocess.run(cmd, capture_output=True, text=True)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertNotIn("preflight:", result.stderr)

    def test_missing(self):
        self.check(thin(), 1, fmt=None)
        self.check(None, 3)
        self.check(thin(), 3, name=None)
        self.check(b"", 3)

    def test_unsupported(self):
        arm = struct.pack("<7I", 0xFEEDFACE, ARM, 9, 2, 0, 0, 0)
        self.check(arm, 4)
        self.check(fat((ARM, arm)), 4)

    def test_truncated(self):
        self.check(thin()[:-1], 1)
        self.check(fat((ARM64, thin()))[:-1], 1)


if __name__ == "__main__":
    unittest.main()
