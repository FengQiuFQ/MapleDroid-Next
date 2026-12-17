#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the exact production target helper, with a precise pre-Music control."""
import argparse
from pathlib import Path
import subprocess


def check(source, work, name):
    text = source.read_text(encoding="utf-8")
    begin, end = "bool is_appleid_target(", "\nbool is_store_target("
    if text.count(begin) != 1 or text.count(end) != 1:
        raise ValueError("production injection helper boundary changed")
    helper = text[text.index(begin):text.index(end)]
    harness = work / (name + ".cpp")
    harness.write_text('#include <cstring>\n#include <cstdio>\n' + helper + r'''
int main() {
    if (!is_appleid_target("AppStore") || !is_appleid_target("accountsd") ||
        is_appleid_target("sapd-ios") || is_appleid_target("MusicWidgets") ||
        is_appleid_target("Weather") || is_appleid_target("not-a-store")) {
        std::fputs("FAIL existing injection scope changed\n", stderr); return 2;
    }
    if (!is_appleid_target("Music")) {
        std::fputs("FAIL Music cannot load the real AppleID consumer\n", stderr); return 1;
    }
    std::puts("PASS Music consumer injection and preserved unrelated scope");
}
''', encoding="utf-8")
    binary = work / name
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(harness), "-o", str(binary)], check=True)
    proc = subprocess.run([str(binary)], capture_output=True, text=True, timeout=3)
    log = proc.stdout + proc.stderr
    (work / (name + ".log")).write_text(log, encoding="utf-8")
    print(name + ": " + log, flush=True)
    return proc.returncode, log


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", required=True, type=Path)
    parser.add_argument("--candidate", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    args = parser.parse_args()
    args.work.mkdir(parents=True, exist_ok=False)
    code, log = check(args.control, args.work, "original")
    if code != 1 or "FAIL Music cannot load the real AppleID consumer" not in log:
        raise AssertionError("original did not fail its exact injection assertion")
    code, log = check(args.candidate, args.work, "candidate")
    if code != 0:
        raise AssertionError("candidate failed the injection contract")


if __name__ == "__main__":
    main()
