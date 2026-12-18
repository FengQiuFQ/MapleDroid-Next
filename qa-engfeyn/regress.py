# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions ARM64 only: independent patches and targeted regressions."""
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys

QA = Path(__file__).resolve().parent
ROOT = QA.parent
PLAN = json.loads((QA / "plan.json").read_text())
BASE = PLAN["base"]
OUT = ROOT / "qa-results"
OUT.mkdir(exist_ok=True)
FLAGS = ["-std=gnu++20", "-O2", "-fno-exceptions", "-fno-rtti", "-pthread",
         "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections"]


def run(args, cwd, log, timeout=120):
    result = sp.run(list(map(str, args)), cwd=cwd, stdout=sp.PIPE, stderr=sp.STDOUT, timeout=timeout)
    log.write(result.stdout)
    log.flush()
    if result.returncode:
        raise RuntimeError(f"exit {result.returncode}: {args[0]}")
    return result.stdout


def fok(cwd, expected, log, mutation=False):
    source = (cwd / "kernel/bsd.cpp").read_text()
    start = source.index("    case B_access: case B_faccessat:")
    end = source.index("    case B_access_extended:", start)
    block = source[start:end]
    if mutation:
        shortcut = "      if (mode == F_OK && have_st) return Sys::ok();\n"
        check = "      if (sandbox::host_path_denied(hp, (amode & W_OK) != 0)) return Sys::fail(d::EPERM_);\n"
        if block.count(shortcut) != 1 or block.count(check) != 1:
            raise ValueError("negative-control anchors")
        block = block.replace(shortcut, "").replace(check, shortcut + check)
    (cwd / "access-case.inc").write_text(block)
    shutil.copyfile(QA / "foktest.cpp", cwd / "foktest.cpp")
    run(["c++", *FLAGS, f"-DEXPECT_FAST={expected}", "foktest.cpp", "-o", "foktest"], cwd, log)
    if mutation:
        result = sp.run(["./foktest"], cwd=cwd, capture_output=True, timeout=10)
        log.write(result.stdout + result.stderr)
        if result.returncode != 1 or b"FAIL sandbox denial precedes metadata shortcut" not in result.stdout:
            raise ValueError("negative control failed to detect sandbox bypass")
    else:
        run(["./foktest"], cwd, log, 10)


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true" or os.uname().machine != "aarch64":
        raise SystemExit("GitHub Actions native ARM64 only")
    results = {}
    for number, item in PLAN["source_provenance"].items():
        cwd = Path(os.environ["RUNNER_TEMP"]) / ("engfeyn-" + number)
        result = {"base": BASE, "source_head": item["head"], "status": "failed"}
        with (OUT / f"{number}.log").open("wb") as log:
            try:
                run(["git", "worktree", "add", "--detach", cwd, BASE], ROOT, log)
                run(["git", "apply", "--check", QA / f"p{number}.diff"], cwd, log)
                run(["git", "apply", "--whitespace=error", QA / f"p{number}.diff"], cwd, log)
                run(["git", "diff", "--check"], cwd, log)
                run(["git", "apply", "--reverse", "--check", QA / f"p{number}.diff"], cwd, log)
                for path in item["paths"]:
                    if path.startswith("kernel/") and path.endswith(".cpp"):
                        run(["c++", *FLAGS, "-fsyntax-only", path], cwd, log)
                args = None
                if number in ("3054", "3055", "3084"):
                    args = ["tests/host/msgtest.cpp", "kernel/ipc.cpp", "kernel/shm.cpp", "kernel/counter.cpp"]
                elif number in ("3014", "3031"):
                    args = ["tests/host/shareabletest.cpp", "kernel/vm.cpp", "kernel/shm.cpp", "kernel/counter.cpp"]
                elif number == "3105":
                    args = ["tests/host/keventservicetest.cpp", "kernel/kevent.cpp"]
                elif number == "3057":
                    args = ["tests/host/ulockresettest.cpp", "-Wl,--wrap=syscall"]
                    run(["sh", "-n", "scripts/test-host.sh"], cwd, log)
                    run(["python3", "scripts/test_host_wrapper.py"], cwd, log)
                elif number == "3051":
                    args = ["tests/host/loaderdyldscantest.cpp"]
                    run(["sh", "-n", "scripts/test-host.sh"], cwd, log)
                    run(["python3", "scripts/test_host_wrapper.py"], cwd, log)
                if args:
                    run(["c++", *FLAGS, *args, "-o", "regression"], cwd, log)
                    run(["timeout", "90", "./regression"], cwd, log)
                else:
                    fok(cwd, 1, log)
                    fok(cwd, 1, log, mutation=True)
                    run(["git", "restore", "kernel/bsd.cpp"], cwd, log)
                    fok(cwd, 0, log)
                result["status"] = "passed"
            except (RuntimeError, ValueError, sp.TimeoutExpired) as exc:
                result["reason"] = str(exc)
                log.write(("\nQA failure: " + str(exc) + "\n").encode())
        results[number] = result
        print(number, result["status"], flush=True)
    (OUT / "regressions.json").write_text(json.dumps(results, indent=2) + "\n")
    if any(r["status"] != "passed" for r in results.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
