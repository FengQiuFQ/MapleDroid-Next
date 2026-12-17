# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the complete Java class against synthetic plists; execute no guest job.

The upstream-control mode records known failures instead of calling them passing
regressions. Normal mode requires every case to pass. Python plistlib independently
generates and checks the binary codec fixtures; only Android Log/chmod are stubs.
"""
import argparse
import datetime
import hashlib
import json
import plistlib
from pathlib import Path
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
UPSTREAM = "76165dcfaa5b2867b44ef09297a07b14756f237b"
LABEL = "com.apple.amsengagementd"
JAVA = ROOT / "tests/host/AppleServicesEnablerTest.java"
TESTS = (
    "codec", "truncation", "restore", "old_stamp", "missing_original",
    "missing_cache", "bad_original", "bad_cache", "repeat", "post_stamp_disable",
    "reprune_after_stamp", "missing_sapd", "removed_sapd", "present_sapd",
    "explicit_binary", "explicit_xml", "legacy_pruned_override",
    "malformed_reference", "malformed_offset", "malformed_count",
)
KNOWN_GAPS = {
    "reprune_after_stamp", "missing_sapd", "removed_sapd",
    "explicit_binary", "explicit_xml", "malformed_reference",
    "malformed_offset", "malformed_count",
}
OBSERVATIONS = {"explicit_binary", "explicit_xml", "malformed_reference", "malformed_offset", "malformed_count"}


def dump(path, value, fmt=plistlib.FMT_BINARY):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(plistlib.dumps(value, fmt=fmt, sort_keys=False))


def fixture(root, test):
    xpc = root / "System/Library/xpc"
    original = {
        f"test.original.{n}": {
            "Label": label, "ProgramArguments": ["/synthetic/not-executed", str(n)],
            "RunAtLoad": True, "KeepAlive": True, "LaunchEvents": {"test.event": {}},
            "MachServices": {"test.endpoint": True}, "Fixture": b"no guest content",
        }
        for n, label in enumerate((LABEL, "com.apple.devicecheckd", "com.apple.ind"))
    }
    original["example.not-selected"] = {"Label": "example.not-selected", "RunAtLoad": True}
    live = {
        "unrelated": {"Label": "example.unrelated", "KeepAlive": True},
        "/System/Library/LaunchDaemons/dev.idroid.test.plist": {"Label": "dev.idroid.test"},
    }
    overrides = {"example.unrelated": True, "example.user-enabled": False}
    if test.startswith("explicit_"):
        live["test.original.0"] = dict(original["test.original.0"])
        live["test.original.1"] = dict(original["test.original.1"])
        overrides.update({LABEL: True, "com.apple.devicecheckd": False})
    if test == "legacy_pruned_override":
        overrides[LABEL] = True
    dump(xpc / "launchd.plist.orig", {"LaunchDaemons": original, "Unrelated": [False, 12]})
    dump(xpc / "launchd.plist", {"LaunchDaemons": live, "Unrelated": [True, 17]})
    dump(root / "pruned.bplist", {"LaunchDaemons": live, "Unrelated": [True, 17]})
    dump(root / "private/var/db/com.apple.xpc.launchd/disabled.plist", overrides,
         plistlib.FMT_XML if test == "explicit_xml" else plistlib.FMT_BINARY)
    if test == "old_stamp":
        (xpc / ".appleservices.enabled").write_text("as-v1\n", encoding="utf-8")
    if test == "missing_original":
        (xpc / "launchd.plist.orig").unlink()
    if test == "missing_cache":
        (xpc / "launchd.plist").unlink()
    for case, file in (("bad_original", "launchd.plist.orig"), ("bad_cache", "launchd.plist")):
        if test == case:
            (xpc / file).write_bytes(b"bplist00" + bytes(40))
    if test in ("present_sapd", "removed_sapd"):
        executable = root / "usr/libexec/sapd-ios"
        executable.parent.mkdir(parents=True, exist_ok=True)
        # Existence-only sentinel, never launched and not a provider implementation.
        executable.write_bytes(b"synthetic, not an executable or a service provider\n")
        executable.chmod(0o700)
    codec = {
        "text": "synthetic \u8bbe\u7f6e \U0001f343", "empty": "", "bools": [True, False],
        "ints": [0, 255, 256, 65535, 65536, 2**32, 2**63 - 1, -1, -(2**63)],
        "data": bytes(range(256)), "date": datetime.datetime(2024, 1, 2, 3, 4, 5),
        "uid": plistlib.UID(65537), "real": [0.5, -2.75], "null": None,
        "wide_refs": {f"entry-{n}": [str(n), n] for n in range(300)},
    }
    dump(root / "codec.bplist", codec)
    raw = bytearray(plistlib.dumps({"a": "b"}, fmt=plistlib.FMT_BINARY))
    raw[-16:-8] = struct.pack(">Q", 255)  # topObject outside the object table
    (root / "malformed_reference.bplist").write_bytes(raw)
    raw = bytearray(plistlib.dumps({"a": "b"}, fmt=plistlib.FMT_BINARY))
    table = struct.unpack(">Q", raw[-8:])[0]
    raw[table] = 255  # first object offset outside this fixture
    (root / "malformed_offset.bplist").write_bytes(raw)
    # One data object claims 255 bytes inside a two-byte object region.
    raw = b"bplist00\x4f\x10\xff\x08" + bytes(6) + b"\x01\x01"
    raw += struct.pack(">QQQ", 1, 0, 11)
    (root / "malformed_count.bplist").write_bytes(raw)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "app/src/dev/idroid/panel/AppleServicesEnabler.java")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--upstream-control", action="store_true")
    parser.add_argument("--suite", choices=("all", "lifecycle", "observations"), default="all")
    parser.add_argument("--report-only", action="store_true",
                        help="record diagnostic probes without asserting product policy")
    args = parser.parse_args()
    source = args.source.resolve()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    generated = out / "stubs"
    log = generated / "android/util/Log.java"
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text("package android.util; public final class Log { "
                   "public static int i(String t,String m){return 0;} "
                   "public static int w(String t,String m,Throwable x){return 0;} }\n", encoding="utf-8")
    chmod = generated / "dev/idroid/panel/GuestFiles.java"
    chmod.parent.mkdir(parents=True, exist_ok=True)
    chmod.write_text("package dev.idroid.panel; final class GuestFiles { "
                     "static void chmod(java.io.File f,int m){} }\n", encoding="utf-8")
    classes = out / "classes"
    classes.mkdir(exist_ok=True)
    subprocess.run(["javac", "--release", "8", "-Xlint:all", "-Xlint:-options", "-Werror",
                    "-d", str(classes), str(source), str(JAVA), str(log), str(chmod)], check=True)
    results = []
    selected = [t for t in TESTS if args.suite == "all" or (t in OBSERVATIONS) == (args.suite == "observations")]
    for test in selected:
        root = out / "fixtures" / test / "root"
        fixture(root, test)
        proc = subprocess.run(["java", "-Xmx128m", "-cp", str(classes),
                               "dev.idroid.panel.AppleServicesEnablerTest", test, str(root)],
                              capture_output=True, text=True, timeout=20)
        message = proc.stdout + proc.stderr
        passed = proc.returncode == 0
        if passed and test == "codec":
            passed = plistlib.loads((root / "codec.bplist").read_bytes()) == plistlib.loads(
                (root / "roundtrip.bplist").read_bytes())
            if not passed:
                message += "independent Python plistlib round trip differed\n"
        (out / (test + ".log")).write_text(message, encoding="utf-8")
        results.append({"case": test, "passed": passed, "exit_code": proc.returncode, "detail": message})
        print(("PASS" if passed else "FAIL") + " " + test, flush=True)
        if not passed:
            print(message.strip(), flush=True)
    failed = {row["case"] for row in results if not row["passed"]}
    report = {"source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
              "suite": args.suite,
              "mode": "diagnostic-observation" if args.report_only else (
                  "known-broken-upstream-control" if args.upstream_control else "strict-candidate"),
              "expected_upstream_ref": UPSTREAM, "results": results, "failed": sorted(failed)}
    (out / "result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.report_only:
        print("Diagnostic observations only: assertions are not approved product policy.")
    elif args.upstream_control:
        print("Upstream control records failures; it is not service acceptance.")
        if failed != KNOWN_GAPS:
            print("Unexpected failure set:", sorted(failed ^ KNOWN_GAPS))
            return 1
    elif failed:
        return 1
    print(f"{len(selected) - len(failed)}/{len(selected)} runtime checks passed; failures={len(failed)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
