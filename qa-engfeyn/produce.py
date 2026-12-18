# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions only: one baseline + one optimization, observers kept separate."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
import zipfile

QA = Path(__file__).resolve().parent
ROOT = QA.parent
TMP = Path(os.environ["RUNNER_TEMP"])
SRC = TMP / "engfeyn-apk"
OUT = ROOT / "device-results"
LIB = "lib/arm64-v8a/libikernel.so"


def run(*args):
    return sp.check_output(list(map(str, args)), cwd=SRC, stderr=sp.STDOUT).decode().strip()


def do(*args):
    sp.run(list(map(str, args)), cwd=SRC, check=True)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def entries(path):
    with zipfile.ZipFile(path) as z:
        names = [f.filename for f in z.infolist() if not f.is_dir() and not f.filename.upper().startswith("META-INF/")]
        if len(names) != len(set(names)):
            raise ValueError("duplicate APK entry")
        return {n: sha(z.read(n)) for n in names}


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("GitHub Actions only")
    OUT.mkdir()
    plan = json.loads((QA / "plan.json").read_text())
    sp.run(["git", "worktree", "add", "--detach", str(SRC), plan["base"]], cwd=ROOT, check=True)
    original = TMP / "official.apk"
    if sha(original.read_bytes()) != "0035e4c9396bb48604e0f329a33d8783d2924b83cd2a6f3bd7b74e94de13d449":
        raise ValueError("official APK mismatch")
    do("apksigner", "verify", original)
    reference = entries(original)
    manifest = {"base": plan["base"], "source_plan": plan, "results": {},
                "official_apk_sha256": sha(original.read_bytes()),
                "ndk": os.environ["NDK_VER"], "instrumented_is_not_performance_control": True}
    certificate = None
    for label, item in plan["variants"].items():
        if run("git", "diff", "--name-only"):
            raise ValueError("unclean independent variant")
        if item["patch"]:
            patch = QA / item["patch"]
            if sha(patch.read_bytes()) != item["patch_sha256"]:
                raise ValueError("patch hash mismatch")
            do("git", "apply", "--whitespace=error", patch)
        print("Building independent variant", label, flush=True)
        do("scripts/build.sh")
        kernel = SRC / "build/android/ikernel"
        with zipfile.ZipFile(original) as source, zipfile.ZipFile(TMP / "unsigned.apk", "w") as dest:
            for info in source.infolist():
                if info.filename.upper().startswith("META-INF/"):
                    continue
                dest.writestr(info, kernel.read_bytes() if info.filename == LIB else source.read(info))
        do("zipalign", "-P", "16", "-f", "4", TMP / "unsigned.apk", TMP / "aligned.apk")
        target = OUT / f"device-{label}.apk"
        do("apksigner", "sign", "--ks", TMP / "ab.p12", "--ks-pass", "pass:android",
           "--v4-signing-enabled", "false", "--out", target, TMP / "aligned.apk")
        signer = run("apksigner", "verify", "--print-certs", target)
        fingerprint = re.search(r"certificate SHA-256 digest: ([a-f0-9]+)", signer).group(1)
        certificate = certificate or fingerprint
        if fingerprint != certificate:
            raise ValueError("signer mismatch")
        do("zipalign", "-c", "-P", "16", "4", target)
        kernel_hash = sha(kernel.read_bytes())
        got = entries(target)
        if got != {**reference, LIB: kernel_hash}:
            raise ValueError("nonkernel payload mismatch")
        manifest["results"][label] = {"apk": sha(target.read_bytes()), "kernel": kernel_hash,
                                       "cert": fingerprint, "payloads": len(got),
                                       "nonkernel_equal": True, "instrumented": item["instrumented"]}
        do("git", "restore", "--worktree", "--", "kernel/bsd.cpp")
        header = SRC / "kernel/engfeyn_fok.h"
        if header.exists():
            header.unlink()
    if len({r["kernel"] for r in manifest["results"].values()}) != len(plan["variants"]):
        raise ValueError("identical variants")
    (OUT / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print("Verified: same signer; all nonkernel payloads identical; four distinct kernels.")


if __name__ == "__main__":
    main()
