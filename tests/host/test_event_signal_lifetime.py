#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only test of the real event lookup, unname and display signal methods.

Gate after the real lookup returns, or during its control-ring publication. The
wire/device is a fixture; it rejects a SET after that object's real destroy.
"""

from pathlib import Path
import os
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'gpu/host/gpu-host.cpp').read_text()
OUT = ROOT / 'build/gpu-host-qa/event-signal-lifetime'


def function(source, signature):
    start = source.index(signature)
    brace = source.index('{', start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


PREAMBLE = r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "reims_graphics_wire.h"
#include "RgfxSharedEventPorts.hpp"
#include "gpu/host/display_events.hpp"
using idroid::EventPort;
using idroid::DisplayEvents;
using namespace std::chrono_literals;
constexpr int32_t kIOReturnSuccess = 0, kIOReturnNotReady = -3;
#define VERBOSE(...) ((void)0)
template<class... Args> void say(const char*, Args...) {}
struct Bytes { const void* data; size_t size; };
template<class T> Bytes bytes_of(const T& value) { return {&value, sizeof value}; }

struct Gate {
  std::mutex lock;
  std::condition_variable changed;
  bool reached = false, open = false;
  void stop() {
    std::unique_lock<std::mutex> hold(lock);
    reached = true; changed.notify_all();
    assert(changed.wait_for(hold, 3s, [&] { return open; }));
  }
  void await() {
    std::unique_lock<std::mutex> hold(lock);
    assert(changed.wait_for(hold, 3s, [&] { return reached; }));
  }
  void release() { std::lock_guard<std::mutex> hold(lock); open = true; changed.notify_all(); }
};

class Host {
 public:
  std::mutex lock_, display_lock_, device_lock;
  std::condition_variable events_changed_;
  DisplayEvents display_events_;
  std::map<uint64_t, EventPort> events_;
  uint32_t display_context_ = 2;
  uint64_t display_ids_ = 100, display_queue_ = 7;
  std::set<uint64_t> live;
  std::vector<uint32_t> operations;
  unsigned sets = 0, stale_sets = 0;
  std::function<void()> after_lookup, before_set;
  bool display_start() { return true; }
  void ready(uint64_t name, uint64_t object, uint64_t value = 0) {
    std::lock_guard<std::mutex> hold(lock_);
    EventPort& port = events_[name]; port.exported = true;
    display_events_.link(port, object); port.imported(value); live.insert(object);
  }
  void post(Bytes message, uint32_t expected = 0, std::vector<uint8_t>* reply = nullptr) {
    RgfxMsgHeader header = {}; memcpy(&header, message.data, sizeof header);
    if (expected) {
      assert(expected == RGFX_EVT_SHARED_EVENT_VALUE && reply);
      RgfxSharedEventValue answer = {}; answer.status = RGFX_STATUS_OK;
      const auto* bytes = reinterpret_cast<const uint8_t*>(&answer);
      reply->assign(bytes, bytes + sizeof answer);
      return;
    }
    if (header.type == RGFX_CMD_SHARED_EVENT_SET_VALUE && before_set) before_set();
    std::lock_guard<std::mutex> hold(device_lock);
    operations.push_back(header.type);
    if (header.type == RGFX_CMD_SHARED_EVENT_SET_VALUE) {
      RgfxSharedEventSetValue set = {}; memcpy(&set, message.data, sizeof set);
      ++sets; stale_sets += !live.count(set.obj_id);
    } else if (header.type == RGFX_CMD_OBJECT_DESTROY) {
      RgfxObjectDestroy destroy = {}; memcpy(&destroy, message.data, sizeof destroy);
      live.erase(destroy.obj_id);
    }
  }
'''

TESTS = r'''
void cancelled_lookup() {
  Host h; h.ready(1, 101); h.ready(2, 202, 4);
  Gate lookup;
  h.after_lookup = [&] { lookup.stop(); };
  auto signal = std::async(std::launch::async, [&] { return h.display_signal(1, 9); });
  lookup.await();
  h.event_unname(1);  // the real method destroys 101 while the lookup's lock is released
  lookup.release();
  const int32_t result = signal.get();
  assert(h.stale_sets == 0 && "a cancelled lookup must not signal a destroyed GPU event");
  assert(result == kIOReturnNotReady && h.sets == 0);
  assert(h.events_.count(1) == 0 && h.events_.at(2).value == 4);
  h.after_lookup = {};
  assert(h.display_signal(2, 8) == kIOReturnSuccess && h.events_.at(2).value == 8);
}
void ordered_destroy() {
  Host h; h.ready(1, 101);
  Gate posting;
  h.before_set = [&] { posting.stop(); };
  auto signal = std::async(std::launch::async, [&] { return h.display_signal(1, 9); });
  posting.await();
  auto destroyed = std::async(std::launch::async, [&] { h.event_unname(1); });
  assert(destroyed.wait_for(20ms) == std::future_status::timeout &&
         "unname must not destroy the event while its SET is being published");
  posting.release();
  assert(signal.get() == kIOReturnSuccess); destroyed.get();
  assert(h.stale_sets == 0 && h.sets == 1 && h.events_.empty());
  assert(h.operations.size() >= 2 && h.operations[0] == RGFX_CMD_SHARED_EVENT_SET_VALUE &&
         h.operations[1] == RGFX_CMD_OBJECT_DESTROY);
}
void ordinary_signals() {
  Host h;
  assert(h.display_signal(55, 1) == kIOReturnNotReady && h.sets == 0);
  h.ready(1, 101, 7); h.ready(2, 202, 3);
  auto first = std::async(std::launch::async, [&] {
    for (unsigned value = 8; value < 72; ++value) assert(h.display_signal(1, value) == 0);
  });
  auto second = std::async(std::launch::async, [&] {
    for (unsigned value = 4; value < 68; ++value) assert(h.display_signal(2, value) == 0);
  });
  first.get(); second.get();
  assert(h.sets == 128 && h.stale_sets == 0);
  assert(h.events_.at(1).value == 71 && h.events_.at(2).value == 67);
  assert(h.display_signal(1, 2) == 0 && h.events_.at(1).value == 71);
}
int main(int argc, char**) {
  if (argc > 1) { cancelled_lookup(); return 0; }
  ordinary_signals(); cancelled_lookup(); ordered_destroy();
  puts("actual signal/unname: ordinary, monotonic, cancelled lookup and publication lifetime passed");
}
'''


def harness(source):
    methods = '\n'.join(function(source, signature) for signature in (
        'uint64_t display_event(', 'void event_unname(', 'int32_t display_signal('))
    # Same gate in the parent and candidate: precisely after lookup releases its lock.
    lookup = '    const uint64_t obj = display_event(name);'
    assert methods.count(lookup) == 1
    methods = methods.replace(lookup, lookup + '\n    if (after_lookup) after_lookup();', 1)
    return PREAMBLE + methods + '\n};\n' + TESTS


class EventSignalLifetime(unittest.TestCase):
    def run_harness(self, source, name, negative=False):
        OUT.mkdir(parents=True, exist_ok=True)
        rvg = Path(os.environ['DISPLAY_SIGNAL_RVG'])
        cpp, binary = OUT / f'{name}.cpp', OUT / name
        cpp.write_text(harness(source))
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O1', '-g', '-pthread',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-Wall', '-Wextra', '-Werror', '-I', str(ROOT),
                        '-I', str(rvg / 'crates/reims-vgpu-graphics/include'),
                        '-I', str(rvg / 'guest/kext/src'), str(cpp), '-o', str(binary)],
                       check=True, timeout=90)
        run = subprocess.run([str(binary)] + (['cancelled'] if negative else []),
                             text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
        (OUT / f'{name}.log').write_text(run.stdout)
        print(f'{name}: exit={run.returncode}\n{run.stdout[:1500]}', flush=True)
        if negative:
            self.assertNotEqual(run.returncode, 0)
            self.assertIn('a cancelled lookup must not signal a destroyed GPU event', run.stdout)
        else:
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_real_lifecycle(self):
        self.run_harness(SOURCE, 'candidate')

    def test_real_old_signal_rejects_the_same_interleaving(self):
        baseline = Path(os.environ['DISPLAY_SIGNAL_BASELINE']).read_text()
        self.run_harness(baseline, 'before', negative=True)


if __name__ == '__main__':
    unittest.main()
