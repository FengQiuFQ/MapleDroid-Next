#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""QA-only comparison of Next reply changes to their real preceding header.

This exercises the actual tables on CPU. It does not run a game, Vulkan, the
Objective-C bundle or the Android bridge, and cannot clear any of those paths.
Run only in GitHub Actions for the fixed 91bbdf2f incident investigation.
"""

from pathlib import Path
import os
import subprocess
import sys


source, out = map(Path, sys.argv[1:])
out.mkdir(parents=True, exist_ok=True)
header = "guest/kext/src/RgfxDeferredAnswers.hpp"
git = ["git", "-C", str(source)]
commit = subprocess.check_output(
    git + ["log", "refs/idroid/base..HEAD", "--format=%H", "--fixed-strings",
           "--grep=kext: skip the free suffix of deferred pipeline answers"], text=True
).splitlines()
assert len(commit) == 1, commit
before = subprocess.check_output(git + ["show", f"{commit[0]}^:{header}"], text=True)
after = (source / header).read_text()
for text, name in ((before, "Before"), (after, "After")):
    text = text.replace("RGFX_DEFERRED_ANSWERS_HPP_", name + "_H")
    text = text.replace("RgfxDeferredAnswers", name)
    (out / f"{name}.hpp").write_text(text)
mutant = after.replace("seqno < __atomic_load_n", "seqno > __atomic_load_n")
assert mutant != after, "the ordering control must change actual production code"
(out / "Mutant.hpp").write_text(
    mutant.replace("RGFX_DEFERRED_ANSWERS_HPP_", "Mutant_H")
          .replace("RgfxDeferredAnswers", "Mutant")
)

driver = r'''
#include "Before.hpp"
#ifdef MUTANT
#include "Mutant.hpp"
#define AFTER Mutant
#else
#include "After.hpp"
#define AFTER After
#endif
#include <array>
#include <cassert>
#include <cstdio>
#include <random>

template<unsigned N, unsigned Share> void run() {
  Before<N, Share, 128> a;
  AFTER<N, Share, 128> b;
  std::array<uint64_t, N> seq{};
  auto reserve = [&](unsigned context, uint64_t s, bool keyed) {
    const uint8_t key[32] = {uint8_t(context), uint8_t(s)};
    const int old = a.reserve(context, keyed ? key : nullptr);
    assert(b.reserve(context, keyed ? key : nullptr) == old);
    if (old >= 0) {
      seq[old] = s;
      __atomic_store_n(a.seqnoOf(old), s, __ATOMIC_RELEASE);
      __atomic_store_n(b.seqnoOf(old), s, __ATOMIC_RELEASE);
    }
    return old;
  };
  auto answer = [&](uint64_t s, unsigned length, unsigned status, unsigned type) {
    RgfxMsgHeader h{};
    h.type = type; h.size = sizeof(h) + length; h.seqno = s;
    std::array<uint8_t, 192> body{};
    static_assert(offsetof(RgfxPipelineReflection, status) >= sizeof(h));
    memcpy(body.data() + offsetof(RgfxPipelineReflection, status) - sizeof(h), &status, 4);
    std::array<uint8_t, 32> ak{}, bk{};
    bool ar = false, br = false;
    bool found = a.answer(h, body.data(), length, &ar, ak.data());
    assert(b.answer(h, body.data(), length, &br, bk.data()) == found);
    assert(ar == br && ak == bk);
  };
  auto take = [&](unsigned context, unsigned capacity) {
    std::array<uint8_t, N * 128> x{}, y{};
    uint32_t p = ~0u, q = ~0u;
    const auto n = a.take(context, x.data(), capacity, &p);
    assert(b.take(context, y.data(), capacity, &q) == n && p == q && x == y);
    return p;
  };
  const unsigned count = N < Share ? N : Share;
  for (unsigned i = 0; i < count; ++i) assert(reserve(1, i + 1, i % 2) >= 0);
  for (unsigned i = count; i > 0; --i)
    answer(i, 112, RGFX_PIPELINE_OK, RGFX_EVT_PIPELINE_REFLECTION);
  assert(take(1, N * 128) == count);
  // Full share, reverse completion and the smallest whole-reply buffer.
  for (unsigned i = 0; i < count; ++i) assert(reserve(1, i + 100, true) >= 0);
  for (unsigned i = count; i > 0; --i)
    answer(i + 99, 112, RGFX_PIPELINE_OK, RGFX_EVT_PIPELINE_REFLECTION);
  for (unsigned i = 0; i < count; ++i) assert(take(1, 128) == 1);
  std::mt19937 random(194222 + N * 31 + Share);
  for (unsigned round = 0; round < 50000; ++round) {
    const unsigned context = random() % 9, slot = random() % N;
    const uint64_t s = seq[slot];
    switch (random() % 13) {
      case 0: a.drop(context); b.drop(context); break;
      case 1: a.cancel(slot); b.cancel(slot); break;
      case 2: a.forget(s); b.forget(s); break;
      case 3: case 4: take(context, random() % (N * 128 + 1)); break;
      case 5: case 6: case 7:
        answer(s, random() % 170, random() % 2,
               random() % 4 ? RGFX_EVT_PIPELINE_REFLECTION : RGFX_EVT_COMPLETE); break;
      case 8: reserve(context, 0, random() % 2); break;
      default: reserve(context, round + 2048, random() % 2);
    }
    assert(int(a.state(context, s)) == int(b.state(context, s)));
    assert(a.held(0) == b.held(0) && a.held(context) == b.held(context));
  }
  for (unsigned context = 1; context < 9; ++context) take(context, N * 128);
  printf("PASS N=%u PerContext=%u: 50000 differential operations\n", N, Share);
}
int main() {
  run<1, 0>(); run<1, 1>(); run<4, 1>(); run<8, 4>();
  run<16, 16>(); run<16, 32>(); run<256, 64>();
  puts("PASS reply bytes, reflection refusals, slot lifetime and take ordering");
}
'''
(out / "differential.cpp").write_text(driver)
flags = ["clang++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
         "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-fno-omit-frame-pointer", "-I" + str(source / "crates/reims-vgpu-graphics/include")]
env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1")
for name, extra in (("candidate", []), ("ordering-control", ["-DMUTANT"])):
    binary = out / name
    subprocess.run(flags + extra + [str(out / "differential.cpp"), "-o", str(binary)], check=True)
    result = subprocess.run([str(binary.resolve())], env=env, text=True, capture_output=True)
    (out / f"{name}.log").write_text(result.stdout + result.stderr)
    if name == "candidate":
        print(result.stdout + result.stderr, end="", flush=True)
        result.check_returncode()
    else:
        assert result.returncode != 0 and "p == q && x == y" in result.stderr, result
        print("PASS deliberate reverse-order mutant rejected by byte comparison", flush=True)
