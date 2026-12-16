# SPDX-License-Identifier: GPL-3.0-or-later
"""Negative controls for the real Host ownership helpers; run in Actions only."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    controls = (
        ("grant", "surface_writes.hpp",
         "    if (holder == b.holds.end() || holder->second <= 0) return false;",
         "    (void)holder;",
         "!index.report(block, next.id, 32, b, 4)"),
        ("acknowledgement", "queue_owners.hpp",
         "q.create.obj_id == queue && q.accepted", "q.create.obj_id == queue",
         "!s.owners.watch(old, wire)"),
    )
    with tempfile.TemporaryDirectory(prefix="surface-owner-") as tmp:
        base = Path(tmp)
        for name, header, old, new, symptom in controls:
            tree = base / name
            (tree / "gpu/host").mkdir(parents=True)
            (tree / "tests/host").mkdir(parents=True)
            for filename in ("surface_writes.hpp", "queue_owners.hpp"):
                shutil.copyfile(ROOT / "gpu/host" / filename, tree / "gpu/host" / filename)
            shutil.copyfile(ROOT / "tests/host/queueownerstest.cpp", tree / "tests/host/queueownerstest.cpp")
            path = tree / "gpu/host" / header
            source = path.read_text()
            assert source.count(old) == 1, (name, "source guard changed")
            path.write_text(source.replace(old, new, 1))
            exe = tree / "queueownerstest"
            subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                            str(tree / "tests/host/queueownerstest.cpp"), "-o", str(exe)],
                           check=True, timeout=60)
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
            assert result.returncode != 0 and symptom in result.stderr, (name, result.stderr)
            print(f"negative {name}: failed at {symptom}", flush=True)


if __name__ == "__main__":
    main()
