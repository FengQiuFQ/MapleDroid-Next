# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise production install/wait and migration order with fake and real children.

Unrelated install helpers are fixtures; lifecycle cases use a fake child and
migration cases execute production fwprep on synthetic old roots. Extracted
methods are unchanged; the separate Android compile checks the complete class.
"""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PANEL = ROOT / "app/src/dev/idroid/panel"
CASES = (
    "silent-normal", "exit-failure", "interrupted-install", "pre-interrupted",
    "missing-helper", "start-failure", "unkillable", "already-exited",
    "timeout-delayed", "timeout-immediate", "cleanup-interrupted", "deadline",
    "interrupt-deadline", "missing-helper-stale", "start-failure-stale", "live-child-stale",
)
SYMPTOM = "cache stamped while fwprep still alive"
MIGRATION_SYMPTOM = "Java restored Apple jobs before fwprep migration succeeded"
BOOT_CASES = ("legacy-then-repair", "explicit-deny-then-repair", "stale-sapd-then-repair")
NO_CHILD_CASES = ("missing-helper-real", "start-failure-real")
NO_CHILD_SYMPTOM = "stale sapd KeepAlive survived when no helper started"


def no_child(java, staging, selected, negative):
    results = []
    for name in selected:
        files = staging / name
        root, native = files / "root", files / "native"
        xpc = root / "System/Library/xpc"
        xpc.mkdir(parents=True)
        native.mkdir()
        if name == "start-failure-real":
            helper = native / "libfwprep.so"
            helper.write_bytes(b"not executable; no child will be returned")
            helper.chmod(0o600)
        cache = xpc / "launchd.plist"
        stamp, original = xpc / ".appleservices.enabled", xpc / "launchd.plist.orig"
        disabled = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
        disabled.parent.mkdir(parents=True)
        sapd = "/System/Library/LaunchDaemons/org.idroid.sapd.plist"
        doc = {"LaunchDaemons": {"native.keep": {"Label": "example.keep", "KeepAlive": True}},
               "unrelated": [False, 3, b"preserve"]}
        live = {**doc, "LaunchDaemons": {**doc["LaunchDaemons"], sapd: {
            "Label": "org.idroid.sapd", "RunAtLoad": True, "KeepAlive": True}}}
        for path, value in [(cache, live), (original, {"LaunchDaemons": {
                "native.not-yet-migrated": {"Label": "com.apple.amsengagementd"}}}),
                (disabled, {"com.apple.amsengagementd": True})]:
            path.write_bytes(plistlib.dumps(value, fmt=plistlib.FMT_BINARY))
        stamp.write_bytes(b"old complete stamp must not advance\n")
        before = {path: path.read_bytes() for path in (original, disabled, stamp)}
        proc = subprocess.run([*java, "install", str(native), str(root)],
                              capture_output=True, text=True, timeout=20)
        log = proc.stdout + proc.stderr
        try:
            assert proc.returncode == 0, log
            diagnostic = "no fwprep in this build" if name == "missing-helper-real" else "cannot register guest daemons"
            assert diagnostic in log, "did not reach the actual missing/start-failure path: " + log
            assert all(path.read_bytes() == value for path, value in before.items()), "native state/user choice advanced"
            current = plistlib.loads(cache.read_bytes())
            assert {**current, "LaunchDaemons": {k: v for k, v in current["LaunchDaemons"].items() if k != sapd}} == doc, \
                "cleanup modified native/unrelated cache content"
            if sapd in current["LaunchDaemons"]:
                raise AssertionError(NO_CHILD_SYMPTOM)
            accepted, detail = not negative, ""
        except AssertionError as error:
            detail = str(error)
            log += "\nAssertionError: " + detail
            accepted = negative and detail == NO_CHILD_SYMPTOM
        (staging / (name + ".log")).write_text(log, encoding="utf-8")
        results.append({"case": name, "accepted": accepted, "detail": detail})
        print(("PASS " if accepted else "FAIL ") + name + (": " + detail if detail else ""))
    return results


def migration(java, staging, fwprep, selected, negative):
    native = staging / "native"
    native.mkdir()
    helper = native / "libfwprep.so"
    shutil.copyfile(fwprep, helper)
    helper.chmod(0o755)
    results = []
    label = "com.apple.fairplayd.A2"
    for name in selected:
        root = staging / "fixtures" / name / "root"
        xpc = root / "System/Library/xpc"
        xpc.mkdir(parents=True)
        original, cache = xpc / "launchd.plist.orig", xpc / "launchd.plist"
        flags = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
        flags.parent.mkdir(parents=True)
        stamp, java_stamp = xpc / ".launchd.pruned", xpc / ".appleservices.enabled"
        job = {"Label": label, "MachServices": {"test.native.endpoint": True},
               "RunAtLoad": True, "KeepAlive": True}
        prior = {"native": {"Label": "com.apple.chronod"}}
        if name == "explicit-deny-then-repair":
            prior[label] = job
        stale = name == "stale-sapd-then-repair"
        sapd_key = "/System/Library/LaunchDaemons/org.idroid.sapd.plist"

        def dump(path, doc):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(plistlib.dumps(doc, fmt=plistlib.FMT_BINARY, sort_keys=False))

        dump(original, {"LaunchDaemons": {**prior, label: job}})
        live = {**prior}
        if stale:
            live[sapd_key] = {"Label": "org.idroid.sapd", "RunAtLoad": True, "KeepAlive": True}
        dump(cache, {"LaunchDaemons": live})
        dump(flags, {label: True, "test.keep": True})
        stamp.write_text("p1-2-v24\n", encoding="utf-8")
        before = {path: path.read_bytes() for path in (original, cache, flags, stamp)}
        log = []

        def install():
            proc = subprocess.run([*java, "install", str(native), str(root)],
                                  capture_output=True, text=True, timeout=45)
            text = proc.stdout + proc.stderr
            child_log = (root.parent / "fwprep-job.log").read_text()
            log.append(text + child_log)
            assert proc.returncode == 0, text
            return text, child_log

        try:
            for _ in range(2):
                text, child_log = install()
                assert "restore SystemVersion.plist" in child_log, child_log
                assert "fwprep job failed" in text, text
                current = plistlib.loads(cache.read_bytes())["LaunchDaemons"]
                if java_stamp.exists() or (current != prior if stale else cache.read_bytes() != before[cache]):
                    raise AssertionError(MIGRATION_SYMPTOM)
                assert all(path.read_bytes() == data for path, data in before.items() if path != cache), \
                    "failed migration changed its source/deny/stamp evidence"
            dump(root / "System/Library/CoreServices/SystemVersion.plist", {"ProductName": "iPhone OS"})
            for _ in range(2):
                text, _ = install()
                assert "fwprep job failed" not in text and java_stamp.exists(), "repaired migration did not succeed"
                assert original.read_bytes() == before[original], "original was changed"
                jobs = plistlib.loads(cache.read_bytes())["LaunchDaemons"]
                restored = [j for j in jobs.values() if isinstance(j, dict) and j.get("Label") == label]
                assert len(restored) == 1, "repaired boot did not restore the job"
                assert not {"RunAtLoad", "KeepAlive", "LaunchEvents"}.intersection(restored[0]), "job became eager"
                overrides = plistlib.loads(flags.read_bytes())
                expected = True if name == "explicit-deny-then-repair" else None
                assert overrides.get(label) == expected, "legacy deny stuck or explicit deny cleared"
                assert overrides["test.keep"] is True, "unrelated user choice lost"
            accepted, detail = not negative, ""
        except AssertionError as error:
            detail = str(error)
            log.append("AssertionError: " + detail)
            accepted = negative and detail == MIGRATION_SYMPTOM
        (staging / (name + ".log")).write_text("\n".join(log), encoding="utf-8")
        results.append({"case": name, "accepted": accepted, "detail": detail})
        print(("PASS " if accepted else "FAIL ") + name + (": " + detail if detail else ""))
    return results


def method(source, signature):
    start = source.index("    " + signature)
    return source[start:source.index("\n    }", start) + 6]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=PANEL / "GuestFiles.java")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--suite", choices=("lifecycle", "migration", "no-child"), default="lifecycle")
    parser.add_argument("--fwprep", type=Path)
    parser.add_argument("--case", choices=CASES + BOOT_CASES + NO_CHILD_CASES)
    parser.add_argument("--negative-control", action="store_true")
    args = parser.parse_args()
    if args.suite == "migration" and not args.fwprep:
        parser.error("migration cases require the built production --fwprep")
    available = {"lifecycle": CASES, "migration": BOOT_CASES, "no-child": NO_CHILD_CASES}[args.suite]
    if args.case and args.case not in available:
        parser.error("case is outside the selected suite")
    control_case = "interrupted-install" if args.suite == "lifecycle" else "legacy-then-repair"
    if args.negative_control and args.suite != "no-child" and args.case != control_case:
        parser.error("the pinned negative control requires --case " + control_case)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix="staging-", dir=out))
    src = staging / "src"
    package = src / "dev/idroid/panel"
    package.mkdir(parents=True)
    source = args.source.read_text(encoding="utf-8")
    daemon = re.search(r"private static (?:void|boolean) daemonJobs\(Context c, File root(?:, boolean packages)?\)", source)
    if not daemon:
        raise AssertionError("production daemonJobs method not found")
    install_sig = "static void install(Context c, File root, boolean enableCamera"
    rootless = install_sig + ", boolean enableSileo)" in source
    methods = [method(source, install_sig + (", boolean enableSileo)" if rootless else ")")),
               method(source, daemon.group())]
    if rootless:
        methods.append("static void install(Context c, File root, boolean enableCamera) { install(c, root, enableCamera, false); }")
    if "    static boolean awaitDaemonJob(" in source:
        methods.append(method(source, "static boolean awaitDaemonJob(Process p, int seconds, int stopMillis)"))
    wrapper = """package dev.idroid.panel;
import android.content.Context;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.util.concurrent.TimeUnit;
final class GuestFiles {
    private static final String TAG = "iDroid";
    static int copyCached(Context c, String path, File root) { return 0; }
    static void timeZone(File root, Device device) {}
    static void registry(Context c, File root) {}
    static void shallowFramebuffer(File root) {}
    static void camera(Context c, File root) {}
    static void chmod(File file, int mode) {}
    static void setGuestMode(File file, int mode, boolean directory) {}
""" + "\n".join(methods) + "\n}\n"
    fixtures = {
        "dev/idroid/panel/GuestFiles.java": wrapper,
        "android/content/Context.java": """package android.content;
public final class Context {
    public static final class Info { public String nativeLibraryDir; }
    private final Info info = new Info();
    public Context(String path) { info.nativeLibraryDir = path; }
    public Info getApplicationInfo() { return info; }
}
""",
        "android/util/Log.java": """package android.util;
import java.util.ArrayList;
import java.util.List;
public final class Log {
    public static final List<String> messages = new ArrayList<>();
    public static int w(String tag, String text) { messages.add(text); return 0; }
    public static int w(String tag, String text, Throwable error) { messages.add(text); return 0; }
    public static int i(String tag, String text) { messages.add(text); return 0; }
}
""",
        "dev/idroid/panel/Device.java": """package dev.idroid.panel;
import android.content.Context;
enum Device {
    PHONE, PAD, WATCH, MAC;
    static Device current(Context c) { return PHONE; }
    boolean ios() { return this == PHONE || this == PAD; }
}
""",
        "dev/idroid/panel/MicLink.java": """package dev.idroid.panel;
import android.content.Context;
import java.io.File;
final class MicLink { static void prepare(Context c, File root) {} }
""",
        "dev/idroid/panel/BluetoothLink.java": """package dev.idroid.panel;
import android.content.Context;
final class BluetoothLink {
    static boolean enabled(Context c) { return false; }
    static boolean allowed(Context c) { return false; }
}
""",
        "dev/idroid/panel/ProcessBuilder.java": """package dev.idroid.panel;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
final class ProcessBuilder {
    private final List<String> arguments;
    private File output;
    ProcessBuilder(String... command) { arguments = new ArrayList<>(Arrays.asList(command)); }
    List<String> command() { return arguments; }
    ProcessBuilder redirectErrorStream(boolean merge) { return this; }
    ProcessBuilder redirectOutput(File file) { output = file; return this; }
    ProcessBuilder redirectError(File file) { return this; }
    Process start() throws IOException {
        GuestJobsLifecycleTest.starts++;
        if (arguments.size() != 4 || !arguments.get(0).endsWith("libfwprep.so")
                || !arguments.get(1).equals("job") || !arguments.get(2).equals("-root"))
            throw new AssertionError("unexpected child command: " + arguments);
        if (GuestJobsLifecycleTest.startFailure) throw new IOException("fixture spawn failure");
        if (GuestJobsLifecycleTest.next == null)
            return new java.lang.ProcessBuilder(arguments).redirectErrorStream(true).redirectOutput(output).start();
        return GuestJobsLifecycleTest.next;
    }
}
""",
    }
    for relative, text in fixtures.items():
        path = src / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    production = [PANEL / "BootWait.java", PANEL / "AppleServicesEnabler.java"]
    if rootless:
        production += [PANEL / "SileoBootstrap.java", PANEL / "SileoDownload.java"]
    tests = ROOT / "tests/host/GuestJobsLifecycleTest.java"
    sources = [*sorted(src.rglob("*.java")), *production, tests]
    classes = staging / "classes"
    classes.mkdir()
    compile_result = subprocess.run([
        "javac", "--release", "8", "-Xlint:all", "-Xlint:-options", "-Werror",
        "-d", str(classes), *map(str, sources),
    ], capture_output=True, text=True, timeout=60)
    (staging / "compile.log").write_text(compile_result.stdout + compile_result.stderr, encoding="utf-8")
    if compile_result.returncode:
        raise AssertionError("strict javac failed:\n" + compile_result.stdout + compile_result.stderr)
    command = ["java", "-ea", "-cp", str(classes), "dev.idroid.panel.GuestJobsLifecycleTest"]
    if args.suite in ("migration", "no-child"):
        selected = [args.case] if args.case else list(available)
        if args.suite == "migration":
            results = migration(command, staging, args.fwprep.resolve(), selected, args.negative_control)
        else:
            results = no_child(command, staging, selected, args.negative_control)
        inputs = [args.source, *production, tests]
        if args.fwprep:
            inputs.append(args.fwprep.resolve())
        report = {"mode": "negative-control" if args.negative_control else "strict",
                  "suite": args.suite, "staging": str(staging), "results": results,
                  "sha256": {str(path): hashlib.sha256(path.read_bytes()).hexdigest()
                             for path in inputs}}
        (out / "result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        if not all(row["accepted"] for row in results):
            raise SystemExit("migration contract did not match the selected control")
        return
    command.append(str(staging / "fixtures"))
    if args.case:
        command.append(args.case)
    result = subprocess.run(command, capture_output=True, text=True, timeout=20)
    log = result.stdout + result.stderr
    (staging / "lifecycle.log").write_text(log, encoding="utf-8")
    selected = [args.case] if args.case else list(CASES)
    if args.negative_control:
        accepted = result.returncode != 0 and ("AssertionError: " + SYMPTOM) in log
    else:
        accepted = result.returncode == 0 and all("PASS " + case + "\n" in log for case in selected)
    report = {
        "mode": "negative-control" if args.negative_control else "strict",
        "source": str(args.source.resolve()), "staging": str(staging),
        "sha256": {str(path): hashlib.sha256(path.read_bytes()).hexdigest()
                   for path in [args.source, *production, tests]},
        "selected": selected, "exit": result.returncode, "accepted": accepted,
        "observed_passes": re.findall(r"^PASS (.+)$", log, re.M),
        "expected_negative_symptom": SYMPTOM if args.negative_control else None,
    }
    (out / "result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(log, end="")
    print(json.dumps(report, indent=2))
    if not accepted:
        raise SystemExit("lifecycle verdict did not match the selected control")


if __name__ == "__main__":
    main()
