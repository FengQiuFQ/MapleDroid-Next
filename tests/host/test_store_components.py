# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic inputs only: no Apple assets, service calls, or guest state."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("store_components", ROOT / "scripts/build-store-components.py")
kit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kit)


class SourceKitTest(unittest.TestCase):
    def test_wrong_revision_stops_before_archive(self):
        with patch.object(kit, "run", return_value="0" * 40):
            with self.assertRaisesRegex(ValueError, "revision"):
                kit.source_check(Path("source"), Path("missing-archive"))

    def test_modified_source_stops_before_build(self):
        with patch.object(kit, "run", side_effect=[kit.ONEIOS, " M tools/sapd/src/main.rs"]):
            with self.assertRaisesRegex(ValueError, "local changes"):
                kit.source_check(Path("source"), Path("missing-archive"))

    def test_corrupt_archive_stops_before_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            archive = Path(temporary) / "archive"
            archive.write_bytes(b"synthetic corrupt archive")
            with patch.object(kit, "run", side_effect=[kit.ONEIOS, ""]):
                with self.assertRaisesRegex(ValueError, "digest"):
                    kit.build(Path("source"), archive, Path(temporary) / "output")
            self.assertFalse((Path(temporary) / "output").exists())

    def test_existing_output_is_preserved(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary)
            marker = output / "marker"
            marker.write_bytes(b"synthetic previous artifact")
            with patch.object(kit, "source_check"):
                with self.assertRaisesRegex(ValueError, "already exists"):
                    kit.build(Path("source"), Path("archive"), output)
            self.assertEqual(marker.read_bytes(), b"synthetic previous artifact")

    def test_source_export_ignores_later_worktree_edits(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "checkout"
            source.mkdir()
            kit.run("git", "init", source)
            component = source / "tools/sapd"
            component.mkdir(parents=True)
            (component / "fairplay_serve.c").write_bytes(b"synthetic pinned source")
            (source / "LICENSE").write_bytes(b"synthetic notice")
            kit.run("git", "-C", source, "add", ".")
            kit.run("git", "-C", source, "-c", "user.name=Fixture",
                    "-c", "user.email=fixture@example.invalid", "-c", "commit.gpgsign=false",
                    "commit", "-m", "synthetic source")
            revision = kit.run("git", "-C", source, "rev-parse", "HEAD")
            (component / "fairplay_serve.c").write_bytes(b"concurrent worktree edit")
            exported = root / "exported"
            with patch.object(kit, "ONEIOS", revision):
                archive = kit.export_source(source, exported)
            self.assertEqual((exported / "tools/sapd/fairplay_serve.c").read_bytes(),
                             b"synthetic pinned source")
            with kit.tarfile.open(archive) as bundle:
                self.assertEqual(bundle.extractfile("tools/sapd/fairplay_serve.c").read(),
                                 b"synthetic pinned source")

    def test_unicorn_snapshot_keeps_the_verified_bytes(self):
        with tempfile.TemporaryDirectory() as temporary:
            archive = Path(temporary) / "archive"
            snapshot = Path(temporary) / "snapshot"
            original = b"synthetic public archive"
            archive.write_bytes(original)
            with patch.object(kit, "UNICORN_SHA256", kit.hashlib.sha256(original).hexdigest()):
                kit.snapshot_archive(archive, snapshot)
                archive.write_bytes(b"concurrent archive replacement")
                self.assertEqual(snapshot.read_bytes(), original)
                with self.assertRaisesRegex(ValueError, "digest"):
                    kit.snapshot_archive(archive, Path(temporary) / "rejected")
            self.assertFalse((Path(temporary) / "rejected").exists())

    def test_missing_binary_is_not_a_manifest_entry(self):
        with self.assertRaisesRegex(ValueError, "regular component"):
            kit.signed_record(Path("missing-binary"))

    def test_wrong_architecture_stops_signature_manifest(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "fixture"
            binary.write_bytes(b"synthetic file")
            with patch.object(kit, "run", return_value="x86_64"):
                with self.assertRaisesRegex(ValueError, "thin arm64"):
                    kit.signed_record(binary)

    def test_companion_requires_its_native_arm64e_slice(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "fixture.dylib"
            binary.write_bytes(b"synthetic file")
            with patch.object(kit, "run", return_value="arm64"):
                with self.assertRaisesRegex(ValueError, "thin arm64e"):
                    kit.signed_record(binary, "arm64e")

    def test_invalid_signature_stops_manifest(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "fixture"
            binary.write_bytes(b"synthetic file")
            with patch.object(kit, "run", side_effect=["arm64", subprocess.CalledProcessError(1, "codesign")]):
                with self.assertRaises(subprocess.CalledProcessError):
                    kit.signed_record(binary)

    def test_verified_signature_records_actual_bytes(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "fixture"
            binary.write_bytes(b"synthetic file")
            cdhash = "ab" * 20
            result = subprocess.CompletedProcess([], 0, "", f"CDHash={cdhash}\n")
            with patch.object(kit, "run", side_effect=["arm64", ""]), \
                    patch.object(kit.subprocess, "run", return_value=result):
                record = kit.signed_record(binary)
            self.assertEqual(record["cdhash"], cdhash)
            self.assertEqual(record["sha256"], kit.hashlib.sha256(b"synthetic file").hexdigest())

    def test_missing_cdhash_is_not_replaced_with_a_placeholder(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "fixture"
            binary.write_bytes(b"synthetic file")
            result = subprocess.CompletedProcess([], 0, "", "no CodeDirectory")
            with patch.object(kit, "run", side_effect=["arm64", ""]), \
                    patch.object(kit.subprocess, "run", return_value=result):
                with self.assertRaisesRegex(ValueError, "CodeDirectory"):
                    kit.signed_record(binary)


if __name__ == "__main__":
    unittest.main()
