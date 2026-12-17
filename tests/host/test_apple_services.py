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
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
UPSTREAM = "76165dcfaa5b2867b44ef09297a07b14756f237b"
LABEL = "com.apple.amsengagementd"
JAVA = ROOT / "tests/host/AppleServicesEnablerTest.java"
CACHE_REGRESSIONS = ("sapd_cache_file", "sapd_cache_parent_file", "sapd_cache_symlink",
                     "sapd_cache_denied", "sapd_cache_stale", "sapd_cache_bad_original")
REGRESSIONS = ("stale_sapd_missing_original", "stale_sapd_bad_original", "stale_sapd_unreadable_original",
               "sapd_removed_during_write", "sapd_added_during_write",
               "sapd_home_file", "sapd_home_symlink", "sapd_home_parent_file") + CACHE_REGRESSIONS
TESTS = (
    "codec", "truncation", "restore", "old_stamp", "missing_original",
    "missing_cache", "bad_original", "bad_cache", "repeat", "post_stamp_disable",
    "reprune_after_stamp", "missing_sapd", "removed_sapd", "present_sapd", "sapd_cache_inputs",
    "explicit_binary", "explicit_xml", "unowned_override",
    "malformed_reference", "malformed_offset", "malformed_count",
) + REGRESSIONS
KNOWN_GAPS = {"codec", "unowned_override",
    "reprune_after_stamp", "missing_sapd", "removed_sapd",
    "explicit_binary", "explicit_xml", "malformed_reference",
    "malformed_offset", "malformed_count",
} | set(REGRESSIONS)
OBSERVATIONS = {"malformed_reference", "malformed_offset", "malformed_count"}
BOOT_TESTS = ("boot_twice", "boot_user_after", "boot_deny_binary", "boot_deny_xml",
              "boot_missing_original", "boot_missing_live", "boot_fresh", "boot_watch")


def dump(path, value, fmt=plistlib.FMT_BINARY):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(plistlib.dumps(value, fmt=fmt, sort_keys=False))


def expected_control_gaps(selected):
    return KNOWN_GAPS.intersection(selected)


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
    if test == "unowned_override":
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
    if test in ("present_sapd", "removed_sapd", "sapd_removed_during_write") \
            or test.startswith(("stale_sapd_", "sapd_home_", "sapd_cache_")):
        executable = root / "usr/libexec/sapd-ios"
        executable.parent.mkdir(parents=True, exist_ok=True)
        # Existence-only sentinel, never launched and not a provider implementation.
        executable.write_bytes(b"synthetic, not an executable or a service provider\n")
        executable.chmod(0o700)
    if test.startswith("sapd_home_"):
        home = root / "private/var/tmp/sapd-home"
        if test == "sapd_home_parent_file":
            home.parent.write_bytes(b"existing user file, not a directory")
        else:
            home.parent.mkdir(parents=True)
            if test == "sapd_home_symlink":
                target = root / "separate-home"
                target.mkdir()
                home.symlink_to(target, target_is_directory=True)
            else:
                home.write_bytes(b"existing user file, not a directory")
    codec = {
        "text": "synthetic \u8bbe\u7f6e \U0001f343", "empty": "", "bools": [True, False],
        "ints": [0, 255, 256, 65535, 65536, 2**32, 2**63 - 1, 2**63, 2**64 - 1, -1, -(2**63)],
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


def boot_check(root, test, fwprep, java):
    """Run the actual production CLI before Java on each boot, on synthetic files."""
    labels = set(subprocess.check_output([*java, "labels", str(root)], text=True).splitlines())
    go = (ROOT / "tools/fwprep/launchd.go").read_text(encoding="utf-8")
    group = re.search(r'var appleServiceLabels = \[\]string\{(.*?)\n}', go, re.S)
    assert group and labels == set(re.findall(r'"([^"]+)"', group[1])), "Go/Java service lists differ"
    xpc = root / "System/Library/xpc"
    cache, original = xpc / "launchd.plist", xpc / "launchd.plist.orig"
    flags = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
    stamp = xpc / ".launchd.pruned"
    source = plistlib.loads(original.read_bytes())
    for label in labels:
        source["LaunchDaemons"][label] = {"Label": label, "RunAtLoad": True,
            "KeepAlive": True, "LaunchEvents": {"test": {}}, "MachServices": {label: True}}
    dump(original, source)
    choices = {"example.unrelated": True, **dict.fromkeys(labels, True)}
    if test in ("boot_deny_binary", "boot_deny_xml"):
        dump(cache, source)
        choices = {LABEL: True, "com.apple.akd": True, "com.apple.devicecheckd": False,
                   "example.unrelated": True}
    dump(flags, choices, plistlib.FMT_XML if test == "boot_deny_xml" else plistlib.FMT_BINARY)
    stamp.write_text("p1-2-v23\n", encoding="utf-8")
    dump(root / "System/Library/CoreServices/SystemVersion.plist",
         {"ProductName": "Watch OS" if test == "boot_watch" else "iPhone OS"})
    if test == "boot_missing_original":
        original.unlink()
    if test == "boot_missing_live":
        cache.unlink()
    if test == "boot_fresh":
        dump(cache, source)
        original.unlink()
        stamp.unlink()
        dump(flags, {"example.unrelated": True})
    missing = test in ("boot_missing_original", "boot_missing_live")
    before = {p: p.read_bytes() if p.exists() else None for p in (cache, original, flags, stamp)}
    native_before = plistlib.loads(before[cache])["LaunchDaemons"] if before[cache] else None
    log = []

    def boot():
        p = subprocess.run([str(fwprep), "job", "-root", str(root)], capture_output=True, text=True, timeout=60)
        log.append("fwprep job exit=" + str(p.returncode) + "\n" + p.stdout + p.stderr)
        assert (p.returncode != 0) == missing, "unexpected fwprep result: " + "".join(log)
        if test != "boot_watch":
            p = subprocess.run([*java, "enable", str(root)], capture_output=True, text=True, timeout=20)
            log.append(p.stdout + p.stderr)
            assert p.returncode == 0, "Java failed: " + "".join(log)

    for cycle in range(2):
        boot()
        if missing:
            assert all((p.read_bytes() if p.exists() else None) == before[p] for p in (original, stamp)), "ambiguous migration changed original/stamp"
            if native_before is None:
                assert not cache.exists(), "invented missing live table"
            else:
                # #241 may repair Next's own registration without trusting live as firmware.
                live = plistlib.loads(cache.read_bytes())["LaunchDaemons"]
                assert all(live.get(k) == v for k, v in native_before.items()), "changed existing native jobs"
                assert all(k in native_before or k.startswith('/System/Library/LaunchDaemons/dev.idroid.')
                           for k in live), "restored native job without original evidence"
            got = plistlib.loads(flags.read_bytes())
            assert all(got.get(k) == v for k, v in choices.items()), "ambiguous migration cleared a choice"
            continue
        got = plistlib.loads(flags.read_bytes())
        jobs = plistlib.loads(cache.read_bytes())["LaunchDaemons"]
        live = {j.get("Label"): j for j in jobs.values() if isinstance(j, dict)}
        for label in labels:
            expected = True if test == "boot_watch" else choices.get(label) if test.startswith("boot_deny") or (test == "boot_user_after" and cycle) else None
            assert got.get(label) == expected, f"cycle {cycle + 1}: {label} override={got.get(label)}, want {expected}"
            assert (label in live) == (test != "boot_watch"), f"cycle {cycle + 1}: {label} registration"
            if label in live:
                assert not ({"RunAtLoad", "KeepAlive", "LaunchEvents"} & live[label].keys()), label
        assert got["example.unrelated"] is True, "lost unrelated override"
        if cycle == 0 and test == "boot_user_after":
            choices = {LABEL: True, "com.apple.akd": True, "com.apple.devicecheckd": False}
            dump(flags, {**got, **choices})
        if cycle == 0 and test.startswith("boot_deny"):
            # Both sources of stamp invalidation must preserve the saved choices.
            doc = plistlib.loads(cache.read_bytes())
            doc["rebuild-test"] = True
            dump(cache, doc)
            sapd = root / "usr/libexec/sapd-ios"
            sapd.parent.mkdir(parents=True, exist_ok=True)
            sapd.write_bytes(b"not a provider, never executed")
            sapd.chmod(0o700)
    if test.startswith("boot_deny"):
        (root / "usr/libexec/sapd-ios").unlink()
        boot()
        got = plistlib.loads(flags.read_bytes())
        assert all(got.get(k) == v for k, v in choices.items()), "sapd removal erased a choice"
    return "".join(log)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "app/src/dev/idroid/panel/AppleServicesEnabler.java")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--upstream-control", action="store_true")
    parser.add_argument("--regression-control", action="store_true",
                        help="require the selected new sapd cases to fail on the pinned pre-fix source")
    parser.add_argument("--suite", choices=("all", "lifecycle", "observations", "boot"), default="all")
    parser.add_argument("--case", choices=TESTS + BOOT_TESTS, action="append")
    parser.add_argument("--fwprep", type=Path, help="built production fwprep CLI for --suite boot")
    parser.add_argument("--report-only", action="store_true",
                        help="record diagnostic probes without asserting product policy")
    args = parser.parse_args()
    if args.regression_control and (args.upstream_control or not args.case or not set(args.case) <= set(REGRESSIONS)):
        parser.error("regression-control requires only explicit sapd regression cases")
    source = args.source.resolve()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    # Retain prior evidence; never reuse a fixture, class or stamp from another invocation.
    stage = Path(tempfile.mkdtemp(prefix="run-", dir=out))
    generated = stage / "stubs"
    log = generated / "android/util/Log.java"
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text("package android.util; public final class Log { "
                   "public static int i(String t,String m){return 0;} "
                   "public static int w(String t,String m,Throwable x){return 0;} }\n", encoding="utf-8")
    chmod = generated / "dev/idroid/panel/GuestFiles.java"
    chmod.parent.mkdir(parents=True, exist_ok=True)
    chmod.write_text("package dev.idroid.panel; final class GuestFiles { "
                     "static void chmod(java.io.File f,int m){} }\n", encoding="utf-8")
    # Keep javac's auxiliaryclass lint strict even when --source has a control filename.
    staged_source = stage / "source/AppleServicesEnabler.java"
    staged_source.parent.mkdir()
    staged_source.write_bytes(source.read_bytes())
    classes = stage / "classes"
    classes.mkdir(exist_ok=True)
    subprocess.run(["javac", "--release", "8", "-Xlint:all", "-Xlint:-options", "-Werror",
                    "-d", str(classes), str(staged_source), str(JAVA), str(log), str(chmod)], check=True)
    results = []
    selected = list(BOOT_TESTS) if args.suite == "boot" else [t for t in TESTS if args.suite == "all" or (t in OBSERVATIONS) == (args.suite == "observations")]
    if args.case:
        selected = list(dict.fromkeys(args.case))
    if any(t in BOOT_TESTS for t in selected) and not args.fwprep:
        parser.error("boot cases require --fwprep pointing at the built production CLI")
    java = ["java", "-Djava.security.manager=allow", "-Xmx128m", "-cp", str(classes),
            "dev.idroid.panel.AppleServicesEnablerTest"]
    for test in selected:
        root = stage / "fixtures" / test / "root"
        fixture(root, test)
        if test in BOOT_TESTS:
            try:
                message = boot_check(root, test, args.fwprep.resolve(), java)
                passed, exit_code = True, 0
            except (AssertionError, subprocess.SubprocessError) as e:
                message, passed, exit_code = str(e), False, 1
        else:
            proc = subprocess.run([*java, test, str(root)],
                              capture_output=True, text=True, timeout=20)
            message = proc.stdout + proc.stderr
            passed, exit_code = proc.returncode == 0, proc.returncode
        if passed and test == "codec":
            passed = plistlib.loads((root / "codec.bplist").read_bytes()) == plistlib.loads(
                (root / "roundtrip.bplist").read_bytes())
            if not passed:
                message += "independent Python plistlib round trip differed\n"
        (out / (test + ".log")).write_text(message, encoding="utf-8")
        results.append({"case": test, "passed": passed, "exit_code": exit_code, "detail": message})
        print(("PASS" if passed else "FAIL") + " " + test, flush=True)
        if not passed:
            print(message.strip(), flush=True)
    failed = {row["case"] for row in results if not row["passed"]}
    report = {"source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
              "suite": args.suite, "staging": str(stage),
              "mode": "diagnostic-observation" if args.report_only else (
                  "known-broken-regression-control" if args.regression_control else (
                  "known-broken-upstream-control" if args.upstream_control else "strict-candidate")),
              "expected_upstream_ref": UPSTREAM, "results": results, "failed": sorted(failed)}
    (out / "result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.report_only:
        print("Diagnostic observations only: assertions are not approved product policy.")
    elif args.regression_control:
        symptoms = {case: ("unusable asset cache still registered a persistent sapd job" if case in CACHE_REGRESSIONS
                          else "stamp resampled sapd after the cache decision" if "during_write" in case
                          else "missing sapd-ios still has a launchd job (KeepAlive loop)") for case in selected}
        if failed != set(selected) or any("AssertionError: " + symptoms[row["case"]] not in row["detail"]
                                          for row in results):
            print("Unexpected regression failure set:", sorted(failed ^ set(selected)))
            return 1
    elif args.upstream_control:
        print("Upstream control records failures; it is not service acceptance.")
        expected = expected_control_gaps(selected)
        if failed != expected:
            print("Unexpected failure set:", sorted(failed ^ expected))
            return 1
    elif failed:
        return 1
    print(f"{len(selected) - len(failed)}/{len(selected)} runtime checks passed; failures={len(failed)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
