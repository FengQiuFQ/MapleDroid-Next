#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only checks of the real bundle build block and Objective-C load fallback.

Tool invocations and device library creation are mocked; these are not GPU pixel tests.
The source argument is the patched public RgfxRotatedSurface.mm, never firmware.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = None


class BuildTest(unittest.TestCase):
    def invoke(self, mode, source=None, stale=False):
        script = (ROOT / "scripts/build-gpu.sh").read_text()
        block = script.split("    # Standalone Metal clients", 1)[1].split("    local CORE=", 1)[0]
        with tempfile.TemporaryDirectory(prefix="turn-build-") as tmp:
            root = Path(tmp)
            src, obj, tools = root / "source/src", root / "obj", root / "bin"
            for p in (src, obj, tools):
                p.mkdir(parents=True)
            (src / "RgfxRotatedSurface.mm").write_text(SOURCE.read_text() if source is None else source)
            if stale:
                (obj / "RgfxTurn.inc").write_text("stale header; must remain disabled")
            mock = tools / "xcrun"
            mock.write_text('''#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import json, os, pathlib, sys
a = sys.argv[1:]
with open(os.environ["MOCK_LOG"], "a") as f: f.write(json.dumps(a) + "\\n")
mode = os.environ["MOCK_MODE"]
if "-v" in a: sys.exit(1 if mode == "missing" else 0)
if (mode == "compile-fail" and "metal" in a or mode == "link-fail" and "metallib" in a): sys.exit(9)
assert "-o" in a
pathlib.Path(a[a.index("-o")+1]).write_bytes(b"synthetic test output, not a metallib")
''')
            mock.chmod(0o755)
            env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ["PATH"],
                       SRC=str(src.parent), OBJ=str(obj), MIN="27.0", OBJC="original-flags",
                       MOCK_LOG=str(root / "calls"), MOCK_MODE=mode)
            # Keep the actual block's set -e behavior and external xxd/sed pipeline.
            result = subprocess.run(["bash", "-ec", "# Standalone Metal clients" + block +
                                     '\nprintf "%s" "$OBJC" > "$OBJ/flags"'], env=env,
                                    capture_output=True, text=True, timeout=30)
            files = {p.name: p.read_text() for p in obj.iterdir() if p.suffix not in (".air", ".metallib")}
            calls = [json.loads(s) for s in (root / "calls").read_text().splitlines()]
            return result, files, calls

    def test_precompile_same_shader_and_enable_only_generated_header(self):
        result, files, calls = self.invoke("available")
        self.assertEqual(result.returncode, 0, result.stderr)
        literal = re.search(r'kRgfxRotateSource = @R"\(\n(.*?)\n\)";', SOURCE.read_text(), re.S)
        self.assertIsNotNone(literal)
        self.assertEqual(files["turn.metal"], literal[1] + "\n")
        self.assertIn("static const unsigned char rgfxTurn[]", files["RgfxTurn.inc"])
        self.assertNotIn("rgfxTurn_len", files["RgfxTurn.inc"])
        self.assertIn("original-flags -DRGFX_EMBED_TURN -I ", files["flags"])
        self.assertEqual(len(calls), 3)
        self.assertIn("-mios-version-min=27.0", calls[1])
        self.assertEqual(calls[2][2], "metallib")

    def test_missing_toolchain_keeps_source_path_even_with_stale_header(self):
        result, files, calls = self.invoke("missing", stale=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(files["flags"], "original-flags")
        self.assertNotIn("turn.metal", files)
        self.assertEqual(len(calls), 1)

    def test_compile_and_link_failures_stop_before_enabling_embed(self):
        for mode in ("compile-fail", "link-fail"):
            with self.subTest(mode=mode):
                result, files, _ = self.invoke(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("flags", files)
                self.assertNotIn("RgfxTurn.inc", files)

    def test_missing_shader_stops_before_compile(self):
        result, files, calls = self.invoke("available", source="// no shader literal\n")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(len(calls), 1)
        self.assertNotIn("flags", files)

    def test_turn_shader_mapping_and_non_loader_code_are_unchanged(self):
        before = SOURCE.with_name("before.mm").read_text()
        after = SOURCE.read_text().replace('#if defined(RGFX_EMBED_TURN)\n#include "RgfxTurn.inc"\n#endif\n\n', "", 1)
        source_call = "library = [device newLibraryWithSource:kRgfxRotateSource options:nil error:&error];"
        begin = after.index("#if defined(RGFX_EMBED_TURN)")
        end = after.index(source_call, begin) + len(source_call)
        after = after[:begin] + "\t\t" + source_call + after[end:]
        self.assertEqual(after, before, "turn shader, aliases, load/store and rotation mapping must stay intact")


class LoadTest(unittest.TestCase):
    def test_real_objc_branch_accept_reject_absent_and_once(self):
        source = SOURCE.read_text()
        block = source.split("\tif (!libraryTried) {", 1)[1].split("\tif (library == nil)\n\t\treturn nil;", 1)[0]
        program = r'''// SPDX-License-Identifier: GPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#include <cstdio>
#include <cstdlib>
static NSString *kRgfxRotateSource = @"synthetic source";
static const unsigned char rgfxTurn[] = {1, 2, 3}; // schema fixture, not a real metallib
static void rgfxLogLine(NSString *format, NSError *error) { (void)format; (void)error; }
@interface TurnDevice : NSObject
@property(nonatomic) bool dataOK;
@property(nonatomic) bool sourceOK;
@property(nonatomic) unsigned dataCalls;
@property(nonatomic) unsigned sourceCalls;
@end
@implementation TurnDevice
- (id)newLibraryWithData:(dispatch_data_t)data error:(NSError **)error {
    (void)data; (void)error; self.dataCalls++; return self.dataOK ? [NSObject new] : nil;
}
- (id)newLibraryWithSource:(NSString *)source options:(id)options error:(NSError **)error {
    (void)source; (void)options; (void)error;
    self.sourceCalls++; return self.sourceOK ? [NSObject new] : nil;
}
@end
static id load(TurnDevice *device) {
    static id library;
    static bool libraryTried;
    if (!libraryTried) {
''' + block + r'''
    return library;
}
int main(int argc, char **argv) {
    (void)rgfxTurn;
    if (argc != 3) return 2;
    @autoreleasepool {
        TurnDevice *d = [TurnDevice new];
        d.dataOK = std::atoi(argv[1]); d.sourceOK = std::atoi(argv[2]);
        id first = load(d); id second = load(d);
        if (first != second) return 3;
        std::printf("%u %u %u\n", d.dataCalls, d.sourceCalls, static_cast<unsigned>(first != nil));
    }
}
'''
        with tempfile.TemporaryDirectory(prefix="turn-load-") as tmp:
            root = Path(tmp)
            path = root / "load.mm"
            path.write_text(program)
            for embedded in (False, True):
                exe = root / ("embedded" if embedded else "source")
                subprocess.run(["xcrun", "clang++", "-std=c++17", "-fobjc-arc", "-Wall", "-Wextra", "-Werror",
                                *( ["-DRGFX_EMBED_TURN"] if embedded else [] ), str(path),
                                "-framework", "Foundation", "-o", str(exe)], check=True, timeout=90)
                for data_ok, source_ok in ((0, 0), (0, 1), (1, 0), (1, 1)):
                    result = subprocess.run([str(exe), str(data_ok), str(source_ok)], check=True,
                                            capture_output=True, text=True, timeout=15)
                    data_calls, source_calls, loaded = map(int, result.stdout.split())
                    self.assertEqual(data_calls, int(embedded), "embedded load must be tried exactly once")
                    self.assertEqual(source_calls, int(not (embedded and data_ok)),
                                     "accepted embedded library should avoid source compilation")
                    self.assertEqual(loaded, int(embedded and data_ok or source_ok))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--phase", choices=("build", "load"), required=True)
    args = parser.parse_args()
    SOURCE = args.source
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(BuildTest if args.phase == "build" else LoadTest)
    raise SystemExit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
