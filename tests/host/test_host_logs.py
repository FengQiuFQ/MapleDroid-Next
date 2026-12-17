#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real Host completion/call paths with a deliberately blocked log sink.

Only the hardware and clock are fixtures. Extract the production methods and
service-loop tail, so moving the emitter back under the lock breaks this test.
Run on GitHub Actions; no GPU, guest firmware or runnable Android package needed.
"""

from pathlib import Path
import os
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "gpu/host/gpu-host.cpp").read_text()
OUT = ROOT / "build/gpu-host-qa/host-logs"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


PREAMBLE = r'''
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace std::chrono_literals;
bool g_verbose = false, g_trace = false, g_surface_flow = false;
unsigned clock_reads = 0;
uint64_t record_now_ns() { ++clock_reads; return 3000000000ull; }
double trace_now_ms() { ++clock_reads; return 123.25; }
constexpr unsigned RGFX_RING_HEADER_SIZE = 16, kProducer = 0, kConsumer = 8;
constexpr unsigned RGFX_EVT_CB_COMPLETE = 1, RGFX_EVT_CB_SUBMITTED = 2,
                   RGFX_EVT_CB_SCHEDULED = 3, kRgfxAccelMethodWaitCompletions = 0x107;
constexpr int kIOReturnNotOpen = -1;
struct RgfxMsgHeader { uint32_t type, size; uint64_t seqno; };
struct RgfxCbComplete { RgfxMsgHeader header; uint64_t gpu_start_ns, gpu_end_ns; };
struct PeerWatcher { struct Watch {}; };
namespace gpulink {
constexpr unsigned kMethod = 2;
struct Request { uint32_t op = kMethod, selector = 0x105; };
struct Reply {};
}
uint64_t load64(volatile uint8_t* p) {
  uint64_t out; memcpy(&out, const_cast<uint8_t*>(p), sizeof out); return out;
}
struct Notice { unsigned count = 0; void notify_all() { ++count; } };
struct Queue {
  struct { uint64_t complete_offset = 0, complete_data_size = 256, obj_id = 7; } create;
  uint64_t registration = 71, completed = 0, last_producer = 0;
};
struct Client {
  std::string name = "original";
  std::vector<Queue> queues{1};
  bool closed = false;
  unsigned calls = 0;
  uint64_t wakes = 0, refusal_cache_hits = 0;
  Notice wakes_changed;
  std::map<uint64_t, std::pair<uint64_t, uint64_t>> calls_noted;
  std::map<uint32_t, uint64_t> submits_noted;
  std::chrono::steady_clock::time_point calls_since;
  uint64_t lat_first_ns = 0, lat_count = 0, lat_sum_ms = 0, lat_max_ms = 0, lat_run_ns = 0;
  uint64_t lat_ms[256] = {};
  uint64_t gpu_first_ns = 0, gpu_buffers = 0, gpu_ns = 0, gpu_longest_ns = 0;
  uint64_t posted_buffers = 0, posted_bytes = 0, passes = 0, computes = 0, blits = 0,
           draws = 0, dispatches = 0;
};
std::mutex sink_lock;
std::condition_variable sink_changed;
bool block_sink = false, entered_sink = false;
std::vector<std::string> printed;
void say(const char* fmt, ...) {
  char line[70u << 10]; va_list ap; va_start(ap, fmt);
  const int n = vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
  assert(n >= 0 && static_cast<size_t>(n) < sizeof line);
  std::unique_lock<std::mutex> hold(sink_lock);
  entered_sink = true; sink_changed.notify_all();
  sink_changed.wait(hold, [] { return !block_sink; });
  printed.emplace_back(line);
}
void await_sink() {
  std::unique_lock<std::mutex> hold(sink_lock);
  assert(sink_changed.wait_for(hold, 2s, [] { return entered_sink; }));
}
void release_sink() {
  std::lock_guard<std::mutex> hold(sink_lock);
  block_sink = false; sink_changed.notify_all();
}
void reset_sink() {
  std::lock_guard<std::mutex> hold(sink_lock);
  printed.clear(); entered_sink = false; block_sink = true;
}
'''

HOST = r'''
class Host {
 public:
  std::mutex lock_, trace_lock_;
  std::vector<Client*> queue_owners_;
  std::vector<uint8_t> memory = std::vector<uint8_t>(272);
  uint8_t* region_ = memory.data();
  uint64_t trace_base_ns_ = 0;
  std::map<std::pair<uint64_t, uint64_t>, std::string> posted_text_;
  std::map<int, int> refused_pipelines_;
  bool close_on_dispatch = false;
  bool saturate_logs = false;
  unsigned posted = 0;
  struct {
    unsigned notifications = 0;
    void completed(uint64_t registration, uint64_t seqno) {
      assert(registration == 71 && seqno == 42); ++notifications;
    }
  } queue_waiters_;
  void take_display_ring() {}
  void note_posted(Client&, Queue&, DeferredLogs* lines) {
    ++posted;
    if (saturate_logs)
      for (unsigned i = 0; i < 128; ++i) lines->append("%01023u", i);
    if (g_surface_flow) lines->append("flow original fixture");
  }
  int dispatch(Client& c, int, const PeerWatcher::Watch*, const gpulink::Request&,
               const uint8_t*, gpulink::Reply&, std::vector<uint8_t>&, bool) {
    if (close_on_dispatch) c.closed = true;
    return 23;
  }
'''

TESTS = r'''
void put_completion(Host& host, uint64_t seqno = 42) {
  RgfxCbComplete record{{RGFX_EVT_CB_COMPLETE, sizeof record, seqno}, 1000000000, 1010000000};
  uint64_t producer = sizeof record;
  memcpy(host.region_ + kProducer, &producer, sizeof producer);
  memcpy(host.region_ + RGFX_RING_HEADER_SIZE, &record, sizeof record);
}
int main() {
  assert(format_log("").empty());
  assert(format_log("%s:%d", "100%", 7) == "100%:7");
  const std::string long_text(4096, 'x');
  assert(format_log("%s!", long_text.c_str()) == long_text + "!");
  {
    DeferredLogs lines;
    const std::string exact(DeferredLogs::kCapacity - 1, 'e');
    lines.append("%s", exact.c_str());  // Complete line, including its NUL, fills the batch.
    lines.append("overflow");
    lines.emit();
    assert(printed.size() == 2 && printed[0] == exact);
    assert(printed[1] == "diagnostic log batch omitted 1 lines");
    printed.clear();
  }
  {
    DeferredLogs lines;
    const std::string oversized(DeferredLogs::kCapacity, 'x');
    lines.append("%s", oversized.c_str());
    lines.append("still complete");  // Do not retain a truncated prefix or poison later lines.
    lines.emit();
    assert(printed.size() == 2 && printed[0] == "still complete");
    assert(printed[1] == "diagnostic log batch omitted 1 lines");
    printed.clear();
  }
  {
    Host host; Client client; host.queue_owners_ = {&client}; put_completion(host);
    clock_reads = 0;
    host.service_pass();
    assert(clock_reads == 0 && printed.empty() && host.posted == 0);
    assert(client.queues[0].completed == 42 && client.wakes == 1);
    assert(host.queue_waiters_.notifications == 1 && client.wakes_changed.count == 1);
    assert(client.lat_count == 0 && client.gpu_buffers == 0);
    host.service_pass();
    assert(host.queue_waiters_.notifications == 1 && client.wakes == 1);
    DeferredLogs logs;
    assert(!host.note_completed(client, client.queues[0], host.region_, 600, &logs));
    logs.emit();
    assert(printed.empty() && clock_reads == 0);
  }
  {
    Host host; Client client; auto& queue = client.queues[0]; put_completion(host);
    g_verbose = g_trace = true;
    client.lat_first_ns = client.gpu_first_ns = 1;
    host.posted_text_[{7, 42}] = " R1170x2532/CS";
    DeferredLogs lines;
    assert(host.note_completed(client, queue, host.region_, sizeof(RgfxCbComplete), &lines));
    assert(host.posted_text_.empty());
    assert(printed.empty());
    lines.emit();
    assert(printed.size() == 4);
    assert(printed[0].find("rec original: seq 42 complete at 123.25") == 0);
    assert(printed[1].find("delivery (") == 0 && printed[2].find("the GPU: original:") == 0);
    assert(printed[3].find("cb original: seq 42") == 0 && printed[3].find("R1170x2532/CS") != std::string::npos);
  }
  for (bool flow : {false, true}) {
    Host host; Client client; host.queue_owners_ = {&client}; put_completion(host);
    g_surface_flow = flow;
    g_verbose = g_trace = !flow;  // --surface-flow is exclusive of verbose tracing.
    clock_reads = 0;
    reset_sink();
    std::thread service([&] { host.service_pass(); });
    await_sink();
    const bool acquired = host.lock_.try_lock();
    assert(acquired && "log sink must not hold Host::lock_");
    assert(client.queues[0].completed == 42 && client.queues[0].last_producer == sizeof(RgfxCbComplete));
    assert(client.wakes == 1 && client.wakes_changed.count == 1);
    assert(host.queue_waiters_.notifications == 1);
    client.name = "replacement"; host.posted_text_.clear();
    host.lock_.unlock();
    release_sink(); service.join();
    if (flow) {
      assert(printed.size() == 1 && printed.front() == "flow original fixture");
      assert(clock_reads == 0 && client.lat_count == 0 && client.gpu_buffers == 0);
    } else {
      assert(printed.front().find("rec original: seq 42") == 0);
    }
  }
  {
    Host host; Client first, later;
    host.queue_owners_ = {&first, &later}; put_completion(host);
    host.saturate_logs = true;
    g_surface_flow = true; g_verbose = g_trace = false;
    reset_sink();
    std::thread service([&] { host.service_pass(); });
    await_sink();
    assert(host.lock_.try_lock());
    assert(first.wakes == 1 && later.wakes == 1);
    assert(first.queues[0].completed == 42 && later.queues[0].completed == 42);
    assert(host.queue_waiters_.notifications == 2);
    host.lock_.unlock();
    release_sink(); service.join();
    assert(printed.size() == 65);  // 64 complete 1 KiB lines, then the explicit gap marker.
    assert(printed.back() == "diagnostic log batch omitted 194 lines");
  }
  g_surface_flow = false;
  g_verbose = true;
  g_trace = false;
  {
    Host host; Client client; gpulink::Request request; gpulink::Reply reply;
    std::vector<uint8_t> bytes;
    client.calls_noted[1] = {1, 5};
    client.calls_since = std::chrono::steady_clock::now() - 2s;
    host.close_on_dispatch = true;
    reset_sink();
    std::thread caller([&] { assert(host.call(client, 0, nullptr, request, nullptr, reply, bytes) == 23); });
    await_sink();
    const bool acquired = host.lock_.try_lock();
    assert(acquired && "call summary sink must not hold Host::lock_");
    assert(client.calls == 0 && client.closed && client.wakes_changed.count == 1);
    assert(client.calls_noted.empty());
    client.name = "replacement";
    host.lock_.unlock();
    release_sink(); caller.join();
    assert(printed.size() == 1 && printed.front().find("calls: original:") == 0);
  }
  puts("Host logs: quiet completions, snapshots, notification order and blocked sinks passed");
}
'''


def harness(source):
    service = function(source, "void service_loop()")
    tail = service[service.rindex("      take_display_ring();"):]
    # Strip only the enclosing for (;;) and function closers.
    tail = tail.rsplit("}", 2)[0]
    methods = "\n".join(function(source, signature) for signature in (
        "int32_t call(", "std::string note_call(", "bool note_completed(",
        "void note_delivery(", "void note_gpu_time("))
    batch = function(source, "class DeferredLogs {") + ";\n"
    return (PREAMBLE + function(source, "std::string format_log(") + batch + HOST + methods
            + "\nvoid service_pass() {\n" + tail + "\n}\n};\n" + TESTS)


class HostLogs(unittest.TestCase):
    def test_trace_and_publication_paths_remain(self):
        for signature in ("bool note_completed(", "std::string note_call(", "void note_delivery(",
                          "void note_gpu_time(", "void note_posted(", "void scan_posted("):
            self.assertNotIn('say(', function(SOURCE, signature))
        self.assertIn('g_trace = g_verbose = true', SOURCE)
        self.assertIn('g_trace_draws = g_trace = g_verbose = true', SOURCE)
        self.assertIn('if (g_verbose || g_surface_flow) note_posted', SOURCE)
        gpu = (ROOT / 'app/src/dev/idroid/panel/Gpu.java').read_text()
        self.assertIn('cmd.addAll(Kernel.lines(new File(home, "gpu-host.args")))', gpu)
        self.assertNotIn('if (flags.isEmpty()) cmd.add("-v")', gpu)
        post = function(SOURCE, 'int32_t post(ControlMessage message, uint32_t reply_type,')
        self.assertLess(post.index('waiters_.try_emplace'), post.index('publish_ring0();'))
        deferred = function(SOURCE, 'int32_t post_deferred(')
        self.assertLess(deferred.index('deferred_answers_.reserve'), deferred.index('publish_ring0();'))
        self.assertLess(deferred.index('__atomic_store_n'), deferred.index('publish_ring0();'))
        batch = function(SOURCE, 'class DeferredLogs {')
        self.assertIn('char text_[kCapacity]', batch)
        self.assertNotIn('std::vector', batch)
        self.assertNotIn('std::string', batch)

    def run_harness(self, source, name, negative=False):
        OUT.mkdir(parents=True, exist_ok=True)
        cpp, binary = OUT / f'{name}.cpp', OUT / name
        cpp.write_text(harness(source))
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-pthread',
                        '-Wall', '-Wextra', '-Werror', str(cpp), '-o', str(binary)], check=True)
        run = subprocess.run([str(binary)], text=True, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=10)
        (OUT / f'{name}.log').write_text(run.stdout)
        if negative:
            self.assertNotEqual(run.returncode, 0, 'negative control unexpectedly passed')
        else:
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_real_paths(self):
        self.run_harness(SOURCE, 'real')

    def test_ungated_delivery_is_rejected(self):
        old = 'if (g_verbose && words[1] >= sizeof done)'
        self.assertEqual(SOURCE.count(old), 1)
        self.run_harness(SOURCE.replace(old, 'if (words[1] >= sizeof done)'), 'ungated', True)

    def test_locked_completion_sink_is_rejected(self):
        old = '      }\n      deferred_logs.emit();'
        self.assertEqual(SOURCE.count(old), 1)
        new = '      deferred_logs.emit();\n      }'
        self.run_harness(SOURCE.replace(old, new), 'locked-completion', True)

    def test_locked_call_sink_is_rejected(self):
        old = '    }\n    if (!call_log.empty()) say("%s", call_log.c_str());'
        self.assertEqual(SOURCE.count(old), 1)
        new = '    if (!call_log.empty()) say("%s", call_log.c_str());\n    }'
        self.run_harness(SOURCE.replace(old, new), 'locked-call', True)

    def test_unreported_overflow_is_rejected(self):
        old = 'if (omitted_) say('
        self.assertEqual(SOURCE.count(old), 1)
        self.run_harness(SOURCE.replace(old, 'if (false && omitted_) say('), 'silent-overflow', True)


if __name__ == '__main__':
    unittest.main(verbosity=2)
