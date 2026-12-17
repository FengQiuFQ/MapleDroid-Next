#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real present index fast gate and immediate-completion race on Actions."""
from pathlib import Path
import os
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'gpu/host/gpu-host.cpp').read_text()
OUT = ROOT / 'build/gpu-host-qa/present-completion'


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
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#include "reims_graphics_wire.h"
#include "RgfxSharedEventPorts.hpp"
using namespace std::chrono_literals;
bool g_surface_flow = false;
struct CountedMutex {
  std::mutex mutex;
  std::atomic<unsigned> locks{0};
  bool (*on_lock)(void*) = nullptr;
  void* context = nullptr;
  void lock() {
    ++locks;
    if (on_lock) on_lock(context);
    mutex.lock();
  }
  void unlock() { mutex.unlock(); }
};
template<class... Args> void say(const char*, Args...) {}
enum class CopyState : uint8_t { kPending, kDrawn, kRefused };
struct CopyWaiter { CopyState state = CopyState::kPending; std::condition_variable changed; };
struct SurfaceBlock { bool making = false, releasing = false; uint64_t offset = 0, cpu_gen = 0, serial = 0; };
struct Bytes { const void* data; size_t size; };
template<class T> Bytes bytes_of(const T& t) { return {&t, sizeof t}; }
'''

HOST = r'''
class Host {
 public:
  CountedMutex present_lock_, surface_lock_;
  std::map<uint64_t, uint32_t> presents_;
  std::map<uint64_t, CopyWaiter> copies_;
  std::map<uint32_t, SurfaceBlock> surfaces_;
  std::atomic<uint64_t> hide_epoch_{0}, pending_present_first_{UINT64_MAX}, pending_present_last_{0};
  std::atomic<bool> present_posting_{false};
  uint32_t present_ids_ = 0;
  uint64_t seqno_ = 40, shown_seqno_ = 0;
  uint64_t shown_block_ = 0;
  uint32_t shown_surface_ = 0, refused_surface_ = 0, presents_refused_ = 0;
  std::function<void(uint64_t)> on_post;
  void post(Bytes, uint32_t, std::vector<uint8_t>*, uint64_t* seq, std::function<bool()>) {
    *seq = ++seqno_;
    if (on_post) on_post(*seq);
  }
'''

WORK = r'''
void completion_lock_work(bool gated) {
  Host h;
  { std::lock_guard<CountedMutex> hold(h.present_lock_); h.post_present(0); }
  const auto seq = h.shown_seqno_;
  h.present_lock_.locks = 0;
  for (uint64_t n = 0; n < 4096; ++n) assert(!h.present_answered(seq + n + 1, RGFX_STATUS_OK));
  const unsigned locks = h.present_lock_.locks;
  printf("ordinary completions=4096 present locks=%u (%s)\n", locks, gated ? "candidate" : "baseline");
  assert(locks == (gated ? 0u : 4096u) && "ordinary GPU completion must not acquire present_lock_");
  assert(h.presents_.size() == 1 && h.present_answered(seq, RGFX_STATUS_OK));
  assert(h.presents_.empty());
}
'''

TESTS = r'''
void issue(Host& h, uint32_t surface = 0) {
  std::lock_guard<CountedMutex> hold(h.present_lock_);
  h.post_present(surface);
}
void ordinary_completions_skip_present_lock() {
  Host h;
  assert(!h.present_answered(7, RGFX_STATUS_OK));
  assert(!h.present_answered(999999, RGFX_STATUS_OK));
  assert(h.present_lock_.locks == 0 && "ordinary GPU completion must not acquire present_lock_");
  issue(h);
  const auto seq = h.shown_seqno_;
  assert(h.present_lock_.locks == 1 && h.pending_present_first_ == seq && h.pending_present_last_ == seq);
  h.present_lock_.locks = 0;
  assert(!h.present_answered(seq - 1, RGFX_STATUS_OK));
  assert(!h.present_answered(seq + 1, RGFX_STATUS_OK));
  assert(h.present_lock_.locks == 0 && "completions outside the outstanding present interval skip the lock");
  assert(h.present_answered(seq, RGFX_STATUS_OK) && "indexed present completion must retain authoritative lookup");
  assert(h.presents_.empty() && h.pending_present_first_ == UINT64_MAX && h.pending_present_last_ == 0);
}
struct Race {
  std::mutex lock;
  std::condition_variable changed;
  bool entered = false, completed = false, recognized = false;
};
bool entered_present_lock(void* raw) {
  auto* race = static_cast<Race*>(raw);
  { std::lock_guard<std::mutex> hold(race->lock); race->entered = true; }
  race->changed.notify_all();
  return true;
}
void reply_can_race_publication_without_losing_index(bool existing = false) {
  Host h; Race race;
  if (existing) issue(h, 1);
  const auto old = h.shown_seqno_;
  std::thread response;
  h.on_post = [&](uint64_t seq) {
    h.present_lock_.on_lock = entered_present_lock;
    h.present_lock_.context = &race;
    response = std::thread([&, seq] {
      const bool recognized = h.present_answered(existing ? old : seq, RGFX_STATUS_OK);
      { std::lock_guard<std::mutex> hold(race.lock);
        race.completed = true; race.recognized = recognized; }
      race.changed.notify_all();
    });
    std::unique_lock<std::mutex> hold(race.lock);
    assert(race.changed.wait_for(hold, 3s, [&] { return race.entered || race.completed; }));
    assert(race.entered && !race.completed && "in-flight reply must wait until its present is indexed");
  };
  {
    std::lock_guard<CountedMutex> hold(h.present_lock_);
    h.post_present(0);
  }
  response.join();
  h.present_lock_.on_lock = nullptr;
  if (existing) assert(h.presents_.size() == 1 && h.present_answered(h.shown_seqno_, RGFX_STATUS_OK));
  assert(h.presents_.empty() && h.pending_present_first_ == UINT64_MAX);
  assert(race.completed && race.recognized);
}
void refusal_and_interleaved_range_preserve_map_semantics() {
  Host h;
  { std::lock_guard<CountedMutex> hold(h.present_lock_);
    h.presents_[10] = 1; h.presents_[30] = 2; h.publish_pending_present_range(); }
  h.present_lock_.locks = 0;
  assert(!h.present_answered(9, RGFX_STATUS_OK));
  assert(!h.present_answered(31, RGFX_STATUS_OK));
  assert(h.present_lock_.locks == 0);
  assert(!h.present_answered(20, RGFX_STATUS_OK));  // conservative range hit; exact map remains authoritative
  assert(h.present_lock_.locks == 1 && h.presents_.size() == 2);
  h.copies_.try_emplace(30);
  assert(h.present_answered(30, 1));
  assert(h.refused_surface_ == 2 && h.copies_.at(30).state == CopyState::kRefused);
  assert(h.pending_present_first_ == 10 && h.pending_present_last_ == 10);
  assert(h.present_answered(10, RGFX_STATUS_OK) && h.presents_.empty());
}
void late_reply_keeps_new_surface_and_copy_lifetime() {
  Host h;
  h.surfaces_[1].offset = 111; h.surfaces_[2].offset = 222;
  issue(h, 1); const auto old = h.shown_seqno_;
  issue(h, 2); const auto current = h.shown_seqno_;
  h.copies_.try_emplace(current);
  assert(h.shown_block_ == 222);
  // The first caller timed out (no copy waiter). A late refusal of its old
  // present still retires that entry without clearing the newer shown block.
  assert(h.present_answered(old, 1));
  assert(h.shown_block_ == 222 && h.refused_surface_ == 1);
  assert(h.copies_.at(current).state == CopyState::kPending);
  assert(h.present_answered(current, RGFX_STATUS_OK));
  assert(h.refused_surface_ == 0 && h.copies_.at(current).state == CopyState::kPending);
  // COMPLETE does not manufacture a drawn notice; the existing IDCP path owns it.
  h.copies_.erase(current);
  h.present_lock_.locks = 0;
  assert(!h.present_answered(current, 1) && h.present_lock_.locks == 0);
  issue(h, 2); const auto refused = h.shown_seqno_;
  h.copies_.try_emplace(refused);
  assert(h.present_answered(refused, 1));
  assert(h.shown_block_ == 0 && h.refused_surface_ == 2);
  assert(h.copies_.at(refused).state == CopyState::kRefused);
  issue(h, 0); const auto hidden = h.shown_seqno_;
  assert(h.shown_surface_ == 0 && h.present_answered(hidden, RGFX_STATUS_OK));
  issue(h, 2); const auto reused = h.shown_seqno_;
  assert(!h.present_answered(refused, 1));
  assert(h.shown_block_ == 222 && h.presents_.count(reused));
  assert(h.present_answered(reused, RGFX_STATUS_OK) && h.presents_.empty());
}
int main() {
  setbuf(stdout, nullptr);
  completion_lock_work(true);
  ordinary_completions_skip_present_lock();
  reply_can_race_publication_without_losing_index();
  reply_can_race_publication_without_losing_index(true);
  refusal_and_interleaved_range_preserve_map_semantics();
  late_reply_keeps_new_surface_and_copy_lifetime();
  puts("present completion: work, publication, interval, refusal, late/reused surface and hide passed");
}
'''

# Exercise the production service-loop owner routing as well as its present
# lookup. A pipeline refusal is a reflection, not a present or a CB completion.
CONTROL_HOST = r'''
  CountedMutex lock_;
  static constexpr uint32_t kPresentCopied = 0x49444350;
  using DeferredAnswers = RgfxDeferredAnswers<256, 64, 128>;
  DeferredAnswers deferred_answers_;
  struct Shared {
    void seed(const void*, uint32_t, uint32_t) {}
    void answered(const void*, uint32_t, const uint8_t*) {}
  } *shared_pipelines_ = nullptr;
  std::map<uint64_t, Waiter> waiters_;
  std::condition_variable replies_changed_, deferred_changed_;
  std::vector<uint8_t> memory = std::vector<uint8_t>(RGFX_RING_HEADER_SIZE + RGFX_CONTROL_RING_DATA_SIZE);
  uint64_t consumed_ = 0, produced_ = 0;
  volatile uint8_t* ring0_complete() { return memory.data(); }
  void arm_control() {}
  template<class Record> void answer(Record record) {
    record.header.size = sizeof record;
    const uint64_t left = RGFX_CONTROL_RING_DATA_SIZE - produced_ % RGFX_CONTROL_RING_DATA_SIZE;
    if (left < sizeof record) {
      const uint32_t pad[] = {RGFX_MSG_PAD, static_cast<uint32_t>(left)};
      memcpy(memory.data() + RGFX_RING_HEADER_SIZE + produced_ % RGFX_CONTROL_RING_DATA_SIZE, pad, sizeof pad);
      produced_ += left;
    }
    memcpy(memory.data() + RGFX_RING_HEADER_SIZE + produced_ % RGFX_CONTROL_RING_DATA_SIZE, &record, sizeof record);
    produced_ += sizeof record;
    memcpy(memory.data() + kProducer, &produced_, sizeof produced_);
  }
'''

CONTROL_TESTS = r'''
void mixed_camera_replies_keep_their_owner() {
  Host h;
  issue(h, 90); const auto first = h.shown_seqno_;
  h.copies_.try_emplace(first);
  const auto pipeline = first + 1, release = first + 2, failed = first + 3;
  h.waiters_.try_emplace(pipeline, RGFX_EVT_PIPELINE_REFLECTION, RGFX_CMD_RENDER_PIPELINE_CREATE);
  h.waiters_.try_emplace(release, RGFX_EVT_COMPLETE, RGFX_CMD_BLOCK_RELEASE);
  h.waiters_.try_emplace(failed, RGFX_EVT_COMPLETE, RGFX_CMD_SURFACE_DOWNLOAD);
  h.seqno_ = failed;
  issue(h, 91); const auto current = h.shown_seqno_;
  h.copies_.try_emplace(current);
  RgfxPipelineReflection refused = {};
  refused.header.type = RGFX_EVT_PIPELINE_REFLECTION; refused.header.seqno = pipeline; refused.header.size = sizeof refused;
  refused.obj_id = 0x123400000001; refused.status = 1;
  RgfxComplete complete = {};
  complete.header.type = RGFX_EVT_COMPLETE; complete.header.seqno = release; complete.status = RGFX_STATUS_OK;
  RgfxComplete error = complete; error.header.seqno = failed; error.status = 1;
  RgfxComplete present = error; present.header.seqno = current;
  struct { RgfxMsgHeader header; } copied = {};
  copied.header.type = Host::kPresentCopied; copied.header.seqno = first;
  h.answer(refused); h.answer(complete); h.answer(error); h.answer(copied); h.answer(present);
  h.control_once();
  const auto& p = h.waiters_.at(pipeline);
  assert(p.done && p.reply.size() == sizeof refused && "pipeline reflection must reach its own waiter");
  assert(memcmp(p.reply.data(), &refused, sizeof refused) == 0 && "pipeline refusal must remain byte exact");
  assert(h.waiters_.at(release).done && h.status_of(h.waiters_.at(release).reply) == RGFX_STATUS_OK &&
         "block release completion must reach its own waiter");
  assert(h.waiters_.at(failed).done && h.status_of(h.waiters_.at(failed).reply) == 1 &&
         "ordinary failure completion must reach its own waiter");
  assert(h.copies_.at(first).state == CopyState::kDrawn);
  assert(h.copies_.at(current).state == CopyState::kRefused);
  assert(h.presents_.count(first) == 1 && !h.presents_.count(current));

  // A detached caller has no reply destination. Its late reflection must not
  // change the newer present of a reused surface or manufacture a drawn notice.
  h.waiters_.erase(pipeline);
  issue(h, 90); const auto reused = h.shown_seqno_;
  h.copies_.try_emplace(reused);
  complete.header.seqno = first;
  h.answer(refused); h.answer(complete); h.answer(copied); h.control_once();
  assert(h.presents_.count(reused) && h.copies_.at(reused).state == CopyState::kPending &&
         "late replies must not complete a reused surface's newer present");
  assert(h.consumed_ == h.produced_);
  puts("camera control routing: refusal bytes, release/failure waiters, copy notice and reused present passed");
}
int main() { mixed_camera_replies_keep_their_owner(); }
'''


def harness(source, baseline=False, control=False):
    signatures = ['uint64_t post_present(', 'bool present_answered(']
    if not baseline:
        signatures += ['void publish_pending_present_range()']
    methods = '\n'.join(function(source, signature) for signature in signatures)
    methods = methods.replace('std::mutex', 'CountedMutex')
    tests = 'int main() { completion_lock_work(false); }' if baseline else TESTS
    extra, headers = '', ''
    if control:
        headers = '''
#include <array>
#include <cstdlib>
#include "RgfxDeferredAnswers.hpp"
#include "gpu/host/control_message.hpp"
using idroid::snapshot_control_reply;
constexpr uint32_t kProducer = offsetof(RgfxRingHeader, producer), kConsumer = offsetof(RgfxRingHeader, consumer);
uint64_t load64(volatile uint8_t* p) { uint64_t n; memcpy(&n, const_cast<uint8_t*>(p), sizeof n); return n; }
void store64(volatile uint8_t* p, uint64_t n) { memcpy(const_cast<uint8_t*>(p), &n, sizeof n); }
'''
        waiter = function(source, 'struct Waiter {') + ';\n'
        flush = function(source, '    auto flush_control = [&]() {') + ';\n'
        drain = function(source, '      for (;;) {\n        uint64_t produced = load64(ring0_complete() + kProducer);')
        extra = (waiter + CONTROL_HOST + function(source, 'static uint32_t status_of(')
                 + '\nvoid control_once() {\n'
                 + 'const uint64_t data = RGFX_CONTROL_RING_DATA_SIZE;\n'
                 + 'std::array<std::vector<uint8_t>, 64> replies; size_t count = 0;\n'
                 + flush + drain + '\n}\n')
        extra = extra.replace('std::mutex', 'CountedMutex')
        tests = TESTS[:TESTS.index('int main() {')] + CONTROL_TESTS
    return PREAMBLE + headers + HOST + methods + extra + '\n};\n' + WORK + tests


class PresentCompletion(unittest.TestCase):
    def run_harness(self, source, name, symptom=None, baseline=False, control=False):
        OUT.mkdir(parents=True, exist_ok=True)
        rvg = Path(os.environ['DISPLAY_PRESENT_RVG'])
        cpp, binary = OUT / f'{name}.cpp', OUT / name
        cpp.write_text(harness(source, baseline, control))
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O1', '-g', '-pthread',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-Wall', '-Wextra', '-Werror',
                        '-I', str(ROOT), '-I', str(rvg / 'crates/reims-vgpu-graphics/include'),
                        '-I', str(rvg / 'guest/kext/src'), str(cpp), '-o', str(binary)],
                       check=True, timeout=90)
        run = subprocess.run([str(binary)],
                             text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
        (OUT / f'{name}.log').write_text(run.stdout)
        print(f'{name}: exit={run.returncode}\n{run.stdout[:1200]}', flush=True)
        if symptom:
            self.assertNotEqual(run.returncode, 0, 'broken completion guard unexpectedly passed')
            self.assertIn(symptom, run.stdout)
        else:
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_production_methods_and_unoptimized_negative_control(self):
        baseline = Path(os.environ['DISPLAY_PRESENT_BASELINE']).read_text()
        self.run_harness(baseline, 'baseline', baseline=True)
        self.run_harness(SOURCE, 'candidate')
        old = SOURCE.replace(
            '    if (!present_posting_.load(std::memory_order_seq_cst) &&\n'
            '        (seqno < pending_present_first_.load(std::memory_order_seq_cst) ||\n'
            '         seqno > pending_present_last_.load(std::memory_order_seq_cst)))\n'
            '      return false;\n', '', 1)
        self.assertNotEqual(old, SOURCE)
        self.run_harness(old, 'old-gate', 'ordinary GPU completion must not acquire present_lock_')

    def test_missing_posting_guard_is_rejected(self):
        old = '    present_posting_.store(true, std::memory_order_seq_cst);'
        self.assertEqual(SOURCE.count(old), 1)
        self.run_harness(SOURCE.replace(old, '', 1), 'early-reply',
                         'in-flight reply must wait until its present is indexed')

    def test_missing_range_publication_is_rejected(self):
        old = '    presents_[seqno] = surface;\n    publish_pending_present_range();'
        self.assertEqual(SOURCE.count(old), 1)
        self.run_harness(SOURCE.replace(old, '    presents_[seqno] = surface;', 1),
                         'unindexed', 'h.presents_.size() == 1 && h.present_answered(seq, RGFX_STATUS_OK)')

    def test_missing_range_retirement_is_rejected(self):
        old = '    presents_.erase(it);\n    publish_pending_present_range();'
        self.assertEqual(SOURCE.count(old), 1)
        self.run_harness(SOURCE.replace(old, '    presents_.erase(it);', 1),
                         'unretired', 'h.presents_.empty() && h.pending_present_first_ == UINT64_MAX')

    def test_camera_control_reply_owners(self):
        self.run_harness(SOURCE, 'camera-control', control=True)

    def test_swallowing_nonpresent_failure_is_rejected(self):
        old = 'if (present_answered(h.seqno, bytes.empty() ? plain.status : status_of(bytes))) continue;'
        self.assertEqual(SOURCE.count(old), 1)
        changed = SOURCE.replace(old, 'present_answered(h.seqno, bytes.empty() ? plain.status : status_of(bytes)); continue;', 1)
        self.run_harness(changed, 'swallowed-failure',
                         'block release completion must reach its own waiter', control=True)


if __name__ == '__main__':
    unittest.main(verbosity=2)
