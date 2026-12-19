#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the pinned real ObjC consumer with synthetic classes and NSURLProtocol."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess

PIN = "8e4f942efdbedd21ca0b25b6224dae0656f706f8"
ROOT = Path(__file__).resolve().parent.parent
SCENARIOS = ["session-error", "class-error", "session-success", "class-success", "empty",
             "http-503", "partial-error", "invalid-input", "unknown-type", "missing-promise",
             "bad-promise", "bad-session-abi", "bad-type-abi", "late-load", "music-role"]
REENTRANT_SCENARIOS = ["reentrant-session-success", "class-reentrant-success",
                       "reentrant-session-error", "class-reentrant-error"]
CONTROLS = {"music-role": "REGRESSION Music has no mescal-only role",
            "session-error": "REGRESSION missing mutable Promise consumer",
            "class-error": "REGRESSION missing mutable Promise consumer",
            "partial-error": "REGRESSION partial response accepted despite transport error"}
TRACE_SCENARIOS = ["trace-session-success", "class-trace-success", "trace-session-error",
                   "trace-http-503", "trace-empty", "trace-rejected-finish", "trace-unknown-error",
                   "trace-cancel-error", "trace-invalid-input", "trace-unknown-type", "trace-budget",
                   "trace-concurrent", "trace-music-success", "trace-excluded-role", "trace-disabled"]


def trace_records(log):
    rows = []
    for line in log.splitlines():
        if not line.startswith("store-mescal "):
            continue
        if not re.fullmatch(r"store-mescal(?: -?[0-9]+){12}", line):
            raise AssertionError("malformed or private native trace row")
        row = list(map(int, line.split()[1:]))
        version, role, entry, phase, seq, size, status, domain, code, elapsed, output, accepted = row
        if not (version == 1 and 1 <= role <= 5 and entry in (1, 2) and phase in (1, 2, 3, 4, 9)
                and 1 <= seq <= 65 and 0 <= size <= 1 << 20 and (status == 0 or 100 <= status <= 599)
                and 0 <= domain <= 5 and -65535 <= code <= 65535 and 0 <= elapsed <= 600000
                and 0 <= output <= 1 << 20 and accepted in (-1, 0, 1)):
            raise AssertionError("native trace row outside its anonymous numeric bounds")
        rows.append(row)
    return rows


def check_trace(case, log):
    rows = trace_records(log)
    if case in ("trace-disabled", "trace-excluded-role"):
        if rows:
            raise AssertionError("disabled or unrelated process emitted native trace")
        return
    if not rows:
        raise AssertionError("REGRESSION native Mescal dispatch/completion events missing")
    if case in ("trace-invalid-input", "trace-unknown-type"):
        count = 10 if case == "trace-invalid-input" else 4
        if len(rows) != count * 2:
            raise AssertionError("native fallback trace count changed")
        for seq in range(1, count + 1):
            group = [r for r in rows if r[4] == seq]
            if [r[3] for r in group] != [1, 4] or group[-1][7:9] != [0, 1 if count == 10 else 5]:
                raise AssertionError("native fallback reason or dispatch association lost")
        return
    count = 64 if case == "trace-budget" else 4 if case == "trace-concurrent" else 1
    overflow = [r for r in rows if r[3] == 9]
    if len(rows) != count * 3 + (case == "trace-budget") or len(overflow) != (case == "trace-budget"):
        raise AssertionError("native trace count or request budget changed")
    if overflow and overflow[0][4:] != [65, 0, 0, 0, 0, 0, 0, -1]:
        raise AssertionError("native trace overflow leaked extra data")
    for seq in range(1, count + 1):
        group = [r for r in rows if r[4] == seq]
        if [r[3] for r in group] != [1, 2, 3]:
            raise AssertionError("native request start/HTTP/Promise association lost")
        if any(r[1] != (4 if case == "trace-music-success" else 1) or
               r[2] != (2 if case.startswith("class-") else 1) or r[5] != 17 for r in group):
            raise AssertionError("native role, selector or length attribution changed")
        http, terminal = group[1:]
        if terminal[-1] != (0 if case == "trace-rejected-finish" else 1):
            raise AssertionError("actual Promise acceptance result lost")
        if case.endswith("error"):
            domain = 0 if case == "trace-unknown-error" else 2
            code = 0 if domain == 0 else -999 if case == "trace-cancel-error" else -1001
            if http[6:9] != [0, domain, code] or terminal[7:9] != [domain, code] or terminal[-2] != 0:
                raise AssertionError("native error domain/code not preserved or not redacted")
        elif case == "trace-http-503":
            if http[6] != 503 or terminal[7:9] != [5, 503] or terminal[-2] != 0:
                raise AssertionError("real HTTP failure and native error are conflated")
        elif case == "trace-empty":
            if http[6] != 200 or terminal[7:9] != [5, 200] or terminal[-2] != 0:
                raise AssertionError("empty HTTP response treated as successful native completion")
        elif http[6] != 200 or terminal[7:9] != [0, 0] or terminal[-2] != 12:
            raise AssertionError("actual success fields lost")


def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--oneios", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    parser.add_argument("--trace-control", type=Path)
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
        selected = CONTROLS if name == "original" else SCENARIOS + REENTRANT_SCENARIOS + TRACE_SCENARIOS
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
            elif scenario in TRACE_SCENARIOS:
                check_trace(scenario, log)
            elif trace_records(log):
                raise AssertionError("ordinary native consumer emitted diagnostic events")
    if failures:
        raise AssertionError(f"candidate failed: {failures}")
    if args.trace_control:
        control = args.work / "trace-control-source"
        shutil.copytree(args.oneios.resolve() / "tools/sapd", control / "tools/sapd")
        run("patch", "--batch", "--fuzz=0", "-p1", "-d", control, "-i", args.trace_control.resolve())
        binary = args.work / "trace-control"
        run("xcrun", "clang++", "-std=c++17", "-fobjc-arc", "-fblocks", "-O1", "-g",
            "-framework", "Foundation", "-framework", "Security", "-lz",
            f'-DONEIOS_APPLEID_SOURCE="{control / "tools/sapd/compat/OneiOSAppleID.mm"}"',
            ROOT / "tests/host/mescal-consumer.mm", "-o", binary)
        observed = subprocess.run([str(binary), "trace-session-success"], capture_output=True, text=True, timeout=12)
        (args.work / "trace-control.log").write_text(observed.stdout + observed.stderr, encoding="utf-8")
        if observed.returncode != 0 or trace_records(observed.stdout + observed.stderr):
            raise AssertionError("b97 native observer control was not the expected functional unobserved request")
        try:
            check_trace("trace-session-success", observed.stdout + observed.stderr)
        except AssertionError as error:
            if str(error) != "REGRESSION native Mescal dispatch/completion events missing":
                raise
            print("b97 precise control: " + str(error), flush=True)
        else:
            raise AssertionError("b97 native observer control did not fail its exact assertion")


if __name__ == "__main__":
    main()
