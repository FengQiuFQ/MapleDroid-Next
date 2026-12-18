# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only narrow count/channel checks; reuse the already-passed product regressions."""
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys

if os.environ.get('GITHUB_ACTIONS') != 'true':
    raise SystemExit('Execution is restricted to GitHub Actions.')
QA = Path(__file__).resolve().parent
SRC = Path(os.environ['CARSON_SRC'])
OUT = Path(os.environ['CARSON_OUT'])
OUT.mkdir(parents=True, exist_ok=True)
DIAG = json.loads((QA / 'diagnostics/manifest.json').read_text())
BASE = '72d455fa2989066a81b62ea94349eeaeaab1c8dd'
PATTERN = re.compile(r'carson schema=1 pid=(\d+) tid=(\d+) kind=(begin|sample) elapsed_ns=(\d+) c=([0-9,]+)')
FLAGS = ['-std=gnu++20', '-O1', '-g', '-UNDEBUG', '-fno-exceptions', '-fno-rtti', '-pthread',
         '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']


def run(*cmd, **kwargs):
    print('+', *map(str, cmd), flush=True)
    return sp.run(list(map(str, cmd)), cwd=SRC, check=True, timeout=120, **kwargs)


def patch(n, reverse=False, diag=False):
    cmd = ['git', 'apply', '--whitespace=error'] + (['-R'] if reverse else [])
    p = QA / ('diagnostics' if diag else 'patches') / (n + '.patch')
    run(*cmd, '--check', p)
    run(*cmd, p)


def samples(path):
    result = []
    for line in path.read_text().splitlines():
        m = PATTERN.search(line)
        if m:
            pid, tid, kind, elapsed, raw = m.groups()
            values = list(map(int, raw.rstrip(',').split(',')))
            assert len(values) == 40
            result.append(dict(kind=kind, elapsed_ns=int(elapsed), counts=values))
    return result


SCALER_MAIN = r'''
#include <cassert>
#include "../../kernel/log.h"
#define CARSON_KERNEL
#include "../../kernel/carson_probe.hpp"
int main(int argc, char** argv) {
  assert(argc == 3);
  const bool neon = atoi(argv[1]) != 0, enabled = atoi(argv[2]) != 0;
  log_init();
  const auto src = yuv(16, 16, k420v), dst = bgra(16, 16), small = bgra(8, 16);
  std::vector<uint8_t> in(src.alloc_size, 128), out(dst.alloc_size), shortout(small.alloc_size);
  scaler::Rect full{0, 0, 16, 16};
  scaler::Box box{0, 0, 16, 16};
  scaler::copy(src, in.data(), full, dst, out.data(), box, 0);
  scaler::copy(src, in.data(), full, dst, out.data(), box, 0, true);
  scaler::copy(src, in.data(), full, dst, out.data(), box, scaler::kMirrorX);
  scaler::copy(src, in.data(), {0, 0, 8, 16}, dst, out.data(), box, 0);
  scaler::copy(src, in.data(), full, small, shortout.data(), {0, 0, 8, 16}, 0);
  const auto& c = carson::probe.counts;
  assert(c[carson::ScalerCopy] == (enabled ? 5 : 0));
  assert(c[carson::Eligible3072] == (enabled ? 1 : 0));
  assert(c[carson::NeonCompleted] == (enabled && neon ? 1 : 0));
  for (auto k : {carson::OverlayFallback, carson::TransformFallback,
                 carson::RectFallback, carson::SizeFallback}) assert(c[k] == (enabled ? 1 : 0));
  if (enabled) {
    assert(c[carson::CopyNs] > 0);
    carson::probe.emit("sample", carson::now_ns());
  }
  puts("narrow scaler count/channel assertions passed");
}
'''

REGISTRY_MAIN = r'''
#include <cassert>
#define CARSON_KERNEL
#include "../../kernel/carson_probe.hpp"
int main(int argc, char** argv) {
  assert(argc == 2);
  const bool fast = atoi(argv[1]) != 0;
  log_init();
  char root[] = "/tmp/carson-registry.XXXXXX";
  assert(mkdtemp(root));
  std::string dir = std::string(root) + "/System/Library/Caches/idroid";
  assert(system(("mkdir -p " + dir).c_str()) == 0);
  std::string file = dir + "/registry.bin";
  std::string bytes("\xd3\0\0\0", 4);
  Val tree = Val::dictOf({{"name", Val("Root")}, {"class", Val("IORegistryEntry")},
      {"chain", Val::arrOf({Val("IORegistryEntry")})}, {"id", Val(1)}, {"planes", Val(3)},
      {"props", Val::dictOf({{"Flag", Val(true)}})},
      {"padding", Val::data(std::string(65536, 'p'))}, {"children", Val::arrOf({})}});
  encode(tree, true, bytes);
  FILE* f = fopen(file.c_str(), "wb");
  assert(f && fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size());
  assert(fclose(f) == 0);
  shm::init(); iokit::init(); iokit::init_panel_power(); path::set_root(root);
  std::string request, value;
  putCStr(request, "Flag"); put32(request, 16);
  assert(ask(2812, 0, request, &value) == 0);
  assert(value.size() >= 8 && value.substr(4,4) == std::string("Yes\0",4));
  const auto first = carson::probe.counts;
  assert(first[carson::RegistryLoads] == 1);
  assert(first[carson::RegistryBytes] == bytes.size());
  assert(first[carson::RegistryLoadNs] > 0);
  assert((first[carson::RegistrySavedObjects] == 0) == fast);
  // Repeated access must not manufacture another load or another completion sample.
  assert(ask(2812, 0, request, &value) == 0);
  assert(carson::probe.counts[carson::RegistryLoads] == 1);
  assert(unlink(file.c_str()) == 0);
  puts("narrow registry one-shot/repeated-load count assertions passed");
}
'''

assert sp.check_output(['git', 'rev-parse', 'HEAD'], cwd=SRC).decode().strip() == BASE
results = {'base': BASE, 'qa_sha': os.environ['GITHUB_SHA'], 'full_regressions_reused_run': 50230220798,
           'scope': 'only-new-counter-and-log-channel-checks', 'variants': {}}
try:
    for n in ['A-kernel', '3072', '3091']:
        if n != 'A-kernel': patch(n)
        patch(n, diag=True)
        for f in DIAG[n]:
            assert sp.check_output(['git', 'hash-object', f['path']], cwd=SRC).decode().strip() == f['new']
        if n in ['A-kernel', '3072']:
            # Reuse only the existing fixture's helpers, not its full main/test sequence.
            prefix = (SRC / 'tests/host/scalertest.cpp').read_text().split('int main() {', 1)[0]
            generated = SRC / 'tests/host/carson-scaler-counts.cpp'
            generated.write_text(prefix + SCALER_MAIN)
            binary = OUT / (n + '-scaler-counts')
            run('c++', *FLAGS, generated, 'kernel/scaler.cpp', 'kernel/log.cpp', '-o', binary)
            for enabled in [False, True]:
                path = OUT / (n + ('-enabled.log' if enabled else '-disabled.log'))
                with path.open('w') as log:
                    result = run(binary, int(n == '3072'), int(enabled), stdout=sp.PIPE, stderr=log,
                        env=dict(os.environ, IDROID_QA_CARSON='1' if enabled else '0'))
                path.with_suffix('.stdout').write_bytes(result.stdout)
                rows = samples(path)
                assert (len(rows) >= 2) if enabled else not rows
                if enabled:
                    assert rows[0]['kind'] == 'begin' and rows[-1]['kind'] == 'sample'
            generated.unlink()
        if n in ['A-kernel', '3091']:
            prefix = (SRC / 'tests/host/iokittest.cpp').read_text().split('int main() {', 1)[0]
            generated = SRC / 'tests/host/carson-registry-counts.cpp'
            generated.write_text(prefix + REGISTRY_MAIN)
            binary = OUT / (n + '-registry-counts')
            run('c++', *FLAGS, generated, 'kernel/iokit.cpp', 'kernel/path.cpp', 'kernel/darwin.cpp',
                'kernel/shm.cpp', 'kernel/counter.cpp', 'kernel/log.cpp', '-o', binary)
            path = OUT / (n + '-registry.log')
            with path.open('w') as log:
                result = run(binary, int(n == '3091'), stdout=sp.PIPE, stderr=log,
                    env=dict(os.environ, IDROID_QA_CARSON='1'))
            path.with_suffix('.stdout').write_bytes(result.stdout)
            rows = samples(path)
            assert rows[0]['kind'] == 'begin' and rows[-1]['kind'] == 'sample'
            assert rows[-1]['counts'][32] == 1 and rows[-1]['counts'][36] > 0
            # A completion sample must exist even if no periodic one-second tick was reached.
            assert sum(r['kind'] == 'sample' for r in rows) >= 1
            generated.unlink()
        patch(n, reverse=True, diag=True)
        if n != 'A-kernel': patch(n, reverse=True)
        results['variants'][n] = {'complete': True, 'synthetic_only': True}
        (OUT / 'result.json').write_text(json.dumps(results, indent=2) + '\n')
    assert not sp.check_output(['git', 'status', '--porcelain', '--untracked-files=no'], cwd=SRC).strip()
    results['complete'] = True
finally:
    (OUT / 'result.json').write_text(json.dumps(results, indent=2) + '\n')
