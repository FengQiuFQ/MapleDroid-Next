#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the pinned real ObjC consumer with synthetic classes and NSURLProtocol."""
import argparse
from pathlib import Path
import shutil
import subprocess

PIN = "8e4f942efdbedd21ca0b25b6224dae0656f706f8"
ROOT = Path(__file__).resolve().parent.parent
SCENARIOS = ["session-error", "class-error", "session-success", "class-success", "empty",
             "http-503", "partial-error", "invalid-input", "unknown-type", "missing-promise",
             "bad-promise", "bad-session-abi", "bad-type-abi", "late-load", "music-role"]
CONTROLS = {"music-role": "REGRESSION Music has no mescal-only role",
            "session-error": "REGRESSION missing mutable Promise consumer",
            "class-error": "REGRESSION missing mutable Promise consumer",
            "partial-error": "REGRESSION partial response accepted despite transport error"}


def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--oneios", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    args = parser.parse_args()
    revision = subprocess.check_output(["git", "-C", str(args.oneios), "rev-parse", "HEAD"], text=True).strip()
    if revision != PIN:
        raise ValueError("wrong OneiOS source revision")
    args.work.mkdir(parents=True, exist_ok=False)
    original = args.oneios.resolve() / "tools/sapd/compat"
    candidate = args.work / "source/tools/sapd/compat"
    shutil.copytree(args.oneios.resolve() / "tools/sapd", candidate.parent)
    patch = ROOT / "scripts/store-components/sapd-reject-incomplete-body.patch"
    if patch.exists():
        run("patch", "--batch", "--fuzz=0", "-p1", "-d", candidate.parents[2], "-i", patch)
    else:
        print("TEST-FIRST candidate still has the pinned original source", flush=True)
    failures = []
    for name, source in [("original", original), ("candidate", candidate)]:
        binary = args.work / name
        run("xcrun", "clang++", "-std=c++17", "-fobjc-arc", "-fblocks", "-O1", "-g",
            "-framework", "Foundation", "-framework", "Security", "-lz",
            f'-DONEIOS_APPLEID_SOURCE="{source / "OneiOSAppleID.mm"}"',
            ROOT / "tests/host/mescal-consumer.mm", "-o", binary)
        selected = CONTROLS if name == "original" else SCENARIOS
        for scenario in selected:
            proc = subprocess.run([str(binary), scenario], capture_output=True, text=True, timeout=12)
            log = proc.stdout + proc.stderr
            (args.work / f"{name}-{scenario}.log").write_text(log, encoding="utf-8")
            print(f"{name}/{scenario}: exit {proc.returncode}\n{log}", flush=True)
            if name == "original":
                if proc.returncode != 1 or CONTROLS[scenario] not in log:
                    raise AssertionError(f"original control did not fail its exact assertion: {scenario}")
            elif proc.returncode != 0:
                failures.append(scenario)
    if failures:
        raise AssertionError(f"candidate failed: {failures}")


if __name__ == "__main__":
    main()
