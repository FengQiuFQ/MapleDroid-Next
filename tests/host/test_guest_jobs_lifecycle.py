# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the production install/wait methods and enabler with one fake child.

Only unrelated install helpers and the child's OS APIs are fixtures. Extracted
methods are unchanged; the separate Android compile checks the complete class.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PANEL = ROOT / "app/src/dev/idroid/panel"
CASES = (
    "silent-normal", "exit-failure", "interrupted-install", "pre-interrupted",
    "missing-helper", "start-failure", "unkillable", "already-exited",
    "timeout-delayed", "timeout-immediate", "cleanup-interrupted", "deadline",
    "interrupt-deadline",
)
SYMPTOM = "cache stamped while fwprep still alive"


def method(source, signature):
    start = source.index("    " + signature)
    return source[start:source.index("\n    }", start) + 6]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=PANEL / "GuestFiles.java")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", choices=CASES)
    parser.add_argument("--negative-control", action="store_true")
    args = parser.parse_args()
    if args.negative_control and args.case != "interrupted-install":
        parser.error("the pinned negative control is interrupted-install only")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix="staging-", dir=out))
    src = staging / "src"
    package = src / "dev/idroid/panel"
    package.mkdir(parents=True)
    source = args.source.read_text(encoding="utf-8")
    daemon = re.search(r"private static (?:void|boolean) daemonJobs\(Context c, File root\)", source)
    if not daemon:
        raise AssertionError("production daemonJobs method not found")
    methods = [method(source, "static void install(Context c, File root, boolean enableCamera)"),
               method(source, daemon.group())]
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
    ProcessBuilder(String... command) { arguments = new ArrayList<>(Arrays.asList(command)); }
    List<String> command() { return arguments; }
    ProcessBuilder redirectErrorStream(boolean merge) { return this; }
    ProcessBuilder redirectOutput(File file) { return this; }
    Process start() throws IOException {
        GuestJobsLifecycleTest.starts++;
        if (arguments.size() != 4 || !arguments.get(0).endsWith("libfwprep.so")
                || !arguments.get(1).equals("job") || !arguments.get(2).equals("-root"))
            throw new AssertionError("unexpected child command: " + arguments);
        if (GuestJobsLifecycleTest.startFailure) throw new IOException("fixture spawn failure");
        if (GuestJobsLifecycleTest.next == null) throw new AssertionError("no expected child");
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
    command = ["java", "-ea", "-cp", str(classes), "dev.idroid.panel.GuestJobsLifecycleTest",
               str(staging / "fixtures")]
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
