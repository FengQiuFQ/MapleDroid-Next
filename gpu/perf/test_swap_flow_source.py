# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only call-site regression; real Host dispatch and run_swap, stubbed I/O."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from swap_flow import report

ROOT = Path(__file__).resolve().parents[2]


class SwapFlowSourceTest(unittest.TestCase):
    def test_dispatch_order_results_and_default_off(self):
        source = (ROOT / "gpu/host/gpu-host.cpp").read_text()
        helpers = source.split("uint64_t flow_now_ns() {", 1)[1].split("void say(", 1)[0]
        dispatch = source.split("        case gpulink::kSwap: {", 1)[1].split("        case gpulink::kPresent:", 1)[0]
        prefix = r'''
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>
#include "kernel/gpu_link.h"
namespace gpulink = idroid::gpulink;
bool g_verbose = false, g_surface_flow = false;
constexpr int kIOReturnSuccess = 0, kIOReturnBadArgument = 1;
std::string calls;
bool waited, accepted, copied_ok, released;
'''
        stubs = r'''
void say(const char* fmt, ...) {
  va_list args; va_start(args, fmt);
  std::printf("gpu-host: "); std::vprintf(fmt, args); std::puts(""); va_end(args);
}
double trace_now_ms() { return 0; }
int display_wait(int, void*, uint64_t, uint64_t, uint64_t, uint64_t*, bool) {
  calls += 'w'; return waited ? 0 : 1;
}
int present(uint32_t, uint64_t* copied, uint64_t, uint64_t, uint64_t, PresentFlow* flow) {
  calls += 'p';
  assert((flow != nullptr) == g_surface_flow);
  if (flow) { flow->before = flow_now_ns(); flow->seq = 77; flow->posted = flow_now_ns(); flow->done = flow_now_ns(); }
  *copied = copied_ok;
  return accepted ? 0 : 1;
}
int display_signal(uint64_t, uint64_t) { calls += 's'; return released ? 0 : 1; }
struct Swaps { void note(double, double, double, double) {} } swaps;
void dispatch(gpulink::Request rq, gpulink::Reply& rp) {
  int fd = -1; std::unique_ptr<int> peer;
  std::atomic<uint64_t> hide_epoch_{0};
  switch (rq.op) { case gpulink::kSwap: {
'''
        suffix = r'''
  }
}
int main() {
  for (int on = 0; on != 2; ++on) {
    g_surface_flow = on;
    for (int mask = 0; mask != 16; ++mask) {
      waited = mask & 1; accepted = mask & 2; copied_ok = mask & 4; released = mask & 8;
      gpulink::Request rq{}; gpulink::Reply rp{};
      rq.op = gpulink::kSwap; rq.scalars_in = 8;
      rq.in[0] = 8; rq.in[1] = 150; rq.in[3] = 20; rq.in[4] = 2;
      rq.in[5] = 50; rq.in[6] = 21; rq.in[7] = 3;
      calls.clear(); dispatch(rq, rp);
      const unsigned expected = !waited ? 1 : !accepted ? 2 : !copied_ok ? 3 : released ? 5 : 4;
      assert(rp.out[0] == expected);
      assert(calls == (!waited ? "w" : !accepted || !copied_ok ? "wp" : "wps"));
      rq.scalars_in = 7; calls.clear(); dispatch(rq, rp);
      assert(rp.result == kIOReturnBadArgument && calls.empty());
    }
  }
}
'''
        with tempfile.TemporaryDirectory(prefix="swap-flow-") as tmp:
            path = Path(tmp)
            cpp, exe = path / "dispatch.cpp", path / "dispatch"
            cpp.write_text(prefix + "uint64_t flow_now_ns() {" + helpers + stubs + dispatch + suffix)
            subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT), str(cpp), "-o", str(exe)], check=True, timeout=60)
            result = subprocess.run([str(exe)], check=True, capture_output=True, text=True, timeout=15)
        # No lines from the default-off half; all sixteen enabled result combinations parse.
        lines = result.stdout.splitlines()
        self.assertEqual(len(lines), 16)
        output = report(["gpu-host: flow-session 1 99 1", *lines], [])
        self.assertEqual(len(output["swaps"]), 16)


if __name__ == "__main__":
    unittest.main()
