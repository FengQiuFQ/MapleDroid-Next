#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real pinned sapd HTTP surface with an unavailable synthetic signer."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("store_components", ROOT / "scripts/build-store-components.py")
kit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kit)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--oneios", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    if kit.run("git", "-C", args.oneios, "rev-parse", "HEAD") != kit.ONEIOS:
        parser.error("OneiOS revision mismatch")
    work = args.work.resolve()
    shutil.copytree(ROOT / "tests/host/sapd-http", work)
    original = subprocess.run(["git", "-C", str(args.oneios), "show",
                               kit.ONEIOS + ":tools/sapd/src/service.rs"],
                              check=True, stdout=subprocess.PIPE).stdout
    service = work / "upstream/tools/sapd/src/service.rs"
    service.parent.mkdir(parents=True)
    # Append only the child test module; production parsing is unchanged.
    service.write_bytes(original + b'\n#[cfg(test)] mod framing_regression { include!(concat!(env!("CARGO_MANIFEST_DIR"), "/framing_tests.rs")); }\n')
    command = ["cargo", "test", "--locked", "--manifest-path", str(work / "Cargo.toml")]
    before = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (work / "before.log").write_text(before.stdout)
    print(before.stdout)
    for name in ("truncated_sign_body_never_enters_signer", "missing_sign_body_never_enters_signer"):
        if before.returncode != 101 or f"test service::framing_regression::{name} ... FAILED" not in before.stdout:
            raise RuntimeError("original surface did not reproduce the expected incomplete-body failure")
    kit.run("cargo", "build", "--locked", "--manifest-path", work / "Cargo.toml", "--bin", "sapd-lifecycle")
    probe = work / "target/debug/sapd-lifecycle"
    for case, failure in (("idle", "idle service entered the signer"),
                          ("original-missing-assets", "signer entered before POST /sign")):
        observed = subprocess.run([str(probe), case], text=True, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=12)
        (work / f"lifecycle-before-{case}.log").write_text(observed.stdout)
        print(observed.stdout)
        if observed.returncode != 101 or failure not in observed.stdout:
            raise RuntimeError("original service did not reproduce unsolicited signer initialisation")
    for name in ("OneiOSAppleID.mm", "OneiOSCompatLogic.h"):
        compat = work / "upstream/tools/sapd/compat" / name
        compat.parent.mkdir(parents=True, exist_ok=True)
        compat.write_bytes(subprocess.check_output([
            "git", "-C", str(args.oneios), "show", kit.ONEIOS + ":tools/sapd/compat/" + name]))
    kit.run("patch", "--batch", "--fuzz=0", "-d", work / "upstream", "-p1", "-i", kit.HTTP_PATCH)
    current = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (work / "current.log").write_text(current.stdout)
    print(current.stdout)
    current.check_returncode()
    kit.run("cargo", "build", "--locked", "--manifest-path", work / "Cargo.toml", "--bin", "sapd-lifecycle")
    for case in ("idle", "missing-assets", "initializing-health", "sign-error"):
        observed = subprocess.run([str(probe), case], text=True, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=12)
        (work / f"lifecycle-current-{case}.log").write_text(observed.stdout)
        print(observed.stdout)
        observed.check_returncode()


if __name__ == "__main__":
    main()
