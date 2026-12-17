#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real Host surface lifecycle with deterministic device replies.

Only the wire/device and region allocator are fixtures. Production surface
methods and SurfaceWrites run unchanged, except a counted offset scalar in the
CPU fixture records table-scan work. Run builds/regressions on Actions only.
"""

from pathlib import Path
import os
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'gpu/host/gpu-host.cpp').read_text()
OUT = ROOT / 'build/gpu-host-qa/surface-offsets'


def function(source, signature):
    start = source.index(signature)
    brace = source.index('{', start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


PREAMBLE = r'''
#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "gpu/host/surface_writes.hpp"
using idroid::SurfaceWrites;
constexpr int32_t kIOReturnSuccess = 0, kIOReturnUnsupported = -1,
                  kIOReturnBadArgument = -2, kIOReturnNoResources = -3,
                  kIOReturnAborted = -4;
constexpr uint32_t RGFX_CMD_SURFACE_PAGES = 1, RGFX_CMD_BLOCK_SHARE = 2,
                   RGFX_CMD_BLOCK_UNSHARE = 3, RGFX_CMD_BLOCK_RELEASE = 4,
                   RGFX_EVT_COMPLETE = 5, RGFX_STATUS_OK = 0, RGFX_STATUS_REFUSED = 1;
constexpr uint64_t kPage = 0x4000, kSurfaceRamBase = 0x100000000ull,
                   kSurfaceSpan = kPage, kSurfaceRunsFrom = 2 * kPage,
                   kSurfaceTotal = kSurfaceRunsFrom + 0x1000,
                   kSurfaceTaken = 3 * kPage, kSurfaceClientsAt = 12;
constexpr uint32_t RGFX_SURFACE_PAGES_CACHED = 1;
bool g_surface_flow = true;
#define VERBOSE(...) ((void)0)
template<class... Args> void say(const char*, Args...) {}
struct Header { uint32_t type = 0; };
struct RgfxBlockGrant { Header header; uint32_t context; uint64_t offset, size; };
using RgfxBlockRelease = RgfxBlockGrant;
struct RgfxPageRun { uint64_t offset, length; };
struct RgfxSurfacePages {
  Header header; uint32_t context, run_count;
  uint64_t block_offset, block_size, runs_offset, length;
};
struct RgfxSurfacePagesCache { uint64_t flags; };
struct RgfxSurfacePagesLayout { uint64_t words[2]; };
constexpr uint32_t RGFX_SURFACE_PAGES_CACHE_OFFSET = sizeof(RgfxSurfacePages),
                   RGFX_SURFACE_PAGES_LAYOUT_OFFSET = sizeof(RgfxSurfacePages) + sizeof(RgfxSurfacePagesCache);
struct Bytes { const uint8_t* data; uint32_t size; };
template<class T> Bytes bytes_of(const T& t) {
  return {reinterpret_cast<const uint8_t*>(&t), sizeof t};
}
uint32_t status_of(const std::vector<uint8_t>& v) {
  return v.empty() ? RGFX_STATUS_REFUSED : v[0];
}
void store32(uint8_t* p, uint32_t v) { memcpy(p, &v, sizeof v); }
namespace gpulink { struct Reply { uint64_t out[5] = {}, map_offset = 0, map_size = 0; }; }
struct Client { uint64_t id; uint32_t context; };
struct Queue { uint64_t registration; };
// Same scalar values/assignments, but count reads to expose a linear search
// without a timing threshold, a particular hash layout or a device benchmark.
struct CountedOffset {
  uint64_t value = 0;
  inline static uint64_t reads = 0;
  CountedOffset(uint64_t n = 0) : value(n) {}
  operator uint64_t() const { ++reads; return value; }
};
'''

HOST = r'''
class Host {
 public:
  std::mutex surface_lock_, blocks_lock_;
  std::condition_variable surface_changed_, blocks_changed_;
  std::map<uint32_t, SurfaceBlock> surfaces_;
  std::unordered_map<uint64_t, SurfaceBlock*> surfaces_by_offset_;
  SurfaceWrites surface_writes_;
  struct { void live(uint64_t, uint64_t) {} } surface_flow_;
  bool surfaces_in_place_ = true;
  uint64_t ram_size_ = 1ull << 30, surface_serials_ = 0, reclaiming_ = 0;
  uint32_t surfaces_refused_ = 0;
  std::vector<uint8_t> memory = std::vector<uint8_t>(kSurfaceTaken * 260);
  uint8_t* region_ = memory.data();
  std::vector<uint64_t> free_;
  uint64_t next_ = kSurfaceTaken;
  uint32_t next_status = RGFX_STATUS_OK;
  int32_t next_result = kIOReturnSuccess;
  std::function<void(uint32_t, uint64_t)> reply_hook;
  std::vector<uint32_t> commands;
  unsigned released = 0;

  bool take_block(uint64_t size, uint64_t alignment, uint64_t* offset) {
    assert(size == kSurfaceTaken && alignment == kPage);
    if (free_.empty()) { *offset = next_; next_ += size; }
    else { *offset = free_.back(); free_.pop_back(); }
    assert(*offset + size <= memory.size());
    return true;
  }
  void begin_reclaim() { ++reclaiming_; }
  void finish_reclaim(uint64_t offset, uint64_t size) {
    assert(size == kSurfaceTaken && reclaiming_);
    assert(!surfaces_by_offset_.count(offset) && "released offset must leave index before reuse");
    --reclaiming_; free_.push_back(offset); ++released;
  }
  bool present_none(const char*, uint64_t) { return true; }
  int32_t post(Bytes bytes, uint32_t expected = 0, std::vector<uint8_t>* reply = nullptr,
               std::nullptr_t = nullptr, std::function<bool()> = {}) {
    const auto type = reinterpret_cast<const Header*>(bytes.data)->type;
    commands.push_back(type);
    if (!expected) return kIOReturnSuccess;
    assert(expected == RGFX_EVT_COMPLETE && reply);
    assert(surface_lock_.try_lock() && "device reply must not hold surface_lock_");
    surface_lock_.unlock();
    const uint64_t offset = type == RGFX_CMD_SURFACE_PAGES
        ? reinterpret_cast<const RgfxSurfacePages*>(bytes.data)->block_offset
        : reinterpret_cast<const RgfxBlockRelease*>(bytes.data)->offset;
    const auto status = std::exchange(next_status, RGFX_STATUS_OK);
    const auto result = std::exchange(next_result, kIOReturnSuccess);
    if (auto hook = std::exchange(reply_hook, {})) hook(type, offset);
    if (result == kIOReturnSuccess) reply->assign(1, status);
    return result;
  }
'''

TESTS = r'''
constexpr Client A{1, 11}, B{2, 22}, Stranger{3, 33};
gpulink::Reply acquire(Host& h, Client c, uint32_t surface) {
  const uint64_t in[8] = {0, 0, kPage, 1, surface, 1, kPage, kPage};
  gpulink::Reply reply;
  assert(h.surface_block(c, in, nullptr, 0, reply, [] { return false; }) == kIOReturnSuccess);
  auto p = h.surfaces_by_offset_.find(reply.map_offset);
  assert(p != h.surfaces_by_offset_.end() && "accepted pages must be indexed");
  assert(p->second == &h.surfaces_.at(surface));
  return reply;
}
int32_t drop(Host& h, Client c, uint64_t offset) { return h.surface_let_go(c, offset); }
void lifecycle() {
  {
    Host h;
    h.reply_hook = [&](uint32_t type, uint64_t offset) {
      assert(type == RGFX_CMD_SURFACE_PAGES);
      assert(!h.surfaces_by_offset_.count(offset) && "unanswered pages must not publish offset");
      assert(drop(h, A, offset) == kIOReturnBadArgument);
    };
    const auto a = acquire(h, A, 5);
    const auto again = acquire(h, A, 5);
    const auto other = acquire(h, B, 5);
    assert(a.out[3] == 1 && again.out[3] == 0 && other.out[3] == 0);
    assert(a.map_offset == again.map_offset && a.out[2] == other.out[2]);
    assert(drop(h, Stranger, a.map_offset) == kIOReturnBadArgument);
    assert(drop(h, A, a.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_.at(5).holds.at(A.id) == 1);
    assert(drop(h, A, a.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_.at(5).holds.count(A.id) == 0 && h.released == 0);
    assert(drop(h, A, a.map_offset) == kIOReturnBadArgument);
    h.reply_hook = [&](uint32_t type, uint64_t offset) {
      assert(type == RGFX_CMD_BLOCK_RELEASE);
      assert(h.surfaces_by_offset_.count(offset) == 1);
      assert(h.surfaces_.at(5).releasing);
      assert(drop(h, B, offset) == kIOReturnBadArgument);
    };
    assert(drop(h, B, a.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_.empty() && h.surfaces_by_offset_.empty() && h.released == 1);
    assert(drop(h, B, a.map_offset) == kIOReturnBadArgument);
  }
  {
    Host h;
    for (int32_t result : {kIOReturnSuccess, kIOReturnAborted}) {
      const uint64_t in[8] = {0, 0, kPage, 1, 7, 1, kPage, kPage};
      gpulink::Reply reply;
      Client a = A;
      h.next_result = result; h.next_status = RGFX_STATUS_REFUSED;
      h.reply_hook = [&](uint32_t, uint64_t offset) {
        assert(!h.surfaces_by_offset_.count(offset) && "unanswered pages must not publish offset");
      };
      const auto rc = h.surface_block(a, in, nullptr, 0, reply, [] { return false; });
      assert(rc == (result == kIOReturnSuccess ? kIOReturnUnsupported : result));
      assert(h.surfaces_.empty() && h.surfaces_by_offset_.empty());
    }
    const auto accepted = acquire(h, A, 7);
    assert(drop(h, A, accepted.map_offset) == kIOReturnSuccess);
  }
  {
    Host h;
    const auto a = acquire(h, A, 9);
    auto* stable = &h.surfaces_.at(9);
    h.next_status = RGFX_STATUS_REFUSED;
    assert(drop(h, A, a.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_by_offset_.at(a.map_offset) == stable);
    assert(!stable->releasing && stable->holds.empty() && h.released == 0);
    const auto b = acquire(h, B, 9);
    assert(b.out[2] == a.out[2] && b.map_offset == a.map_offset && b.out[3] == 0);
    h.surface_writes_.report(*stable, B.id, b.map_offset, 91, 2);
    assert(stable->writes.size() == 1);
    assert(drop(h, B, b.map_offset) == kIOReturnSuccess);
    // A late completion must not follow a List* into an erased map node (#202).
    h.surface_writes_.retire(91, 2);
    assert(h.surfaces_.empty() && h.surfaces_by_offset_.empty());
    const auto reused_offset = acquire(h, A, 10);
    assert(reused_offset.map_offset == a.map_offset && reused_offset.out[2] > a.out[2]);
    assert(drop(h, B, a.map_offset) == kIOReturnBadArgument);
    assert(h.surface_writes_.report(h.surfaces_.at(10), A.id, a.map_offset, 91, 3));
    h.surface_writes_.retire(91, 2);
    assert(h.surfaces_.at(10).writes.size() == 1);
    assert(drop(h, A, reused_offset.map_offset) == kIOReturnSuccess);
    h.surface_writes_.retire(91, 3);
    const auto reused_id = acquire(h, B, 9);
    assert(reused_id.out[2] > reused_offset.out[2]);
    assert(drop(h, A, reused_id.map_offset) == kIOReturnBadArgument);
    assert(drop(h, B, reused_id.map_offset) == kIOReturnSuccess);
  }
  {
    Host h; Client a = A, b = B;
    const auto first = acquire(h, a, 20);
    acquire(h, a, 20);  // teardown drops all asks, not one reference
    const auto shared = acquire(h, a, 21);
    acquire(h, b, 21);
    h.surface_let_go_all(a, {});
    assert(!h.surfaces_by_offset_.count(first.map_offset));
    assert(h.surfaces_by_offset_.count(shared.map_offset) && h.surfaces_.at(21).holds.size() == 1);
    h.next_status = RGFX_STATUS_REFUSED;
    assert(drop(h, b, shared.map_offset) == kIOReturnSuccess);
    h.surfaces_release_unheld(a);
    assert(h.surfaces_.empty() && h.surfaces_by_offset_.empty() && h.released == 2);
  }
  puts("surface offsets: shared holds, in-flight/failed pages, refused retry, close, ID/offset reuse and writes passed");
}
void work_bound() {
  Host h; std::vector<uint64_t> offsets;
  for (uint32_t i = 1; i <= 256; ++i) {
    offsets.push_back(acquire(h, A, i).map_offset);
    acquire(h, A, i);  // one remaining hold keeps nodes live during this batch
  }
  CountedOffset::reads = 0;
  for (auto offset : offsets) assert(drop(h, A, offset) == kIOReturnSuccess);
  printf("ordinary drops=256, surface-offset scalar reads=%llu\n", (unsigned long long)CountedOffset::reads);
  fflush(stdout);
  assert(CountedOffset::reads <= 256 && "ordinary drops must not scan live surfaces");
}
void preview_slots() {
  Host h;
  for (uint32_t frame = 0; frame < 24; ++frame) {
    const uint32_t surface = 100 + frame % 3;
    const auto camera = acquire(h, A, surface);
    const auto consumer = acquire(h, B, surface);
    auto* live = &h.surfaces_.at(surface);
    const uint64_t write = frame * 2 + 1;
    assert(camera.map_offset == consumer.map_offset && camera.out[2] == consumer.out[2]);
    assert(h.surface_writes_.report(*live, A.id, camera.map_offset, 91, write));
    assert(drop(h, B, consumer.map_offset) == kIOReturnSuccess);
    // The producer's final drop can fail while the device still owns a view.
    h.next_result = frame % 2 ? kIOReturnAborted : kIOReturnSuccess;
    h.next_status = RGFX_STATUS_REFUSED;
    assert(drop(h, A, camera.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_by_offset_.at(camera.map_offset) == live && !live->releasing);
    assert(live->holds.empty() && live->written && live->writes.size() == 1);
    const auto retry = acquire(h, B, surface);
    assert(retry.out[2] == camera.out[2] && !retry.out[3]);
    h.surface_writes_.retire(91, write);
    assert(live->writes.empty() && live->written && "completion retirement must preserve dirty pixels");
    assert(h.surface_writes_.report(*live, B.id, retry.map_offset, 92, write + 1));
    h.surface_writes_.retire(91, UINT64_MAX);
    assert(live->writes.size() == 1 && "old producer retirement must not erase the new consumer write");
    h.surface_writes_.retire(92, write + 1);
    assert(drop(h, A, retry.map_offset) == kIOReturnBadArgument);
    assert(drop(h, B, retry.map_offset) == kIOReturnSuccess);
    assert(h.surfaces_.empty() && h.surfaces_by_offset_.empty());
    // Both the slot ID and allocation offset can recur. Old completion records
    // must not keep a pointer to the erased block or retire the new write.
    const auto next = acquire(h, Stranger, surface);
    assert(next.map_offset == retry.map_offset && next.out[2] > retry.out[2]);
    auto& fresh = h.surfaces_.at(surface);
    assert(h.surface_writes_.report(fresh, Stranger.id, next.map_offset, 93, write + 2));
    h.surface_writes_.retire(91, UINT64_MAX); h.surface_writes_.retire(92, UINT64_MAX);
    assert(fresh.writes.size() == 1 && "old slot completions must not retire a reused slot's write");
    h.surface_writes_.retire(93, write + 2);
    assert(drop(h, Stranger, next.map_offset) == kIOReturnSuccess);
  }
  puts("preview slots: 24 rotations, refused/aborted release retry, dirty retirement and ID/offset reuse passed");
}
int main(int argc, char**) { if (argc > 1) work_bound(); else { lifecycle(); preview_slots(); work_bound(); } }
'''


def harness(source):
    block = function(source, 'struct SurfaceBlock {') + ';\n'
    block = block.replace('uint64_t offset = 0;', 'CountedOffset offset = 0;')
    signatures = ('int32_t surface_block(', 'int32_t surface_let_go(',
                  'void surface_drop(', 'bool surface_release(',
                  'void surfaces_release_unheld(', 'void surface_let_go_all(')
    methods = '\n'.join(('template<class Gone>\n' if i == 0 else '') + function(source, signature)
                        for i, signature in enumerate(signatures))
    return PREAMBLE + block + HOST + methods + '\n};\n' + TESTS


class SurfaceOffsets(unittest.TestCase):
    def run_harness(self, source, name, symptom=None, work_only=False):
        OUT.mkdir(parents=True, exist_ok=True)
        cpp, binary = OUT / f'{name}.cpp', OUT / name
        cpp.write_text(harness(source))
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O1', '-g', '-pthread',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-Wall', '-Wextra', '-Werror', '-I', str(ROOT), str(cpp), '-o', str(binary)],
                       check=True, timeout=90)
        run = subprocess.run([str(binary)] + (['work'] if work_only else []), text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=20)
        (OUT / f'{name}.log').write_text(run.stdout)
        print(f'{name}: exit={run.returncode}\n{run.stdout[:1400]}', flush=True)
        if symptom:
            self.assertNotEqual(run.returncode, 0, 'negative control unexpectedly passed')
            self.assertIn(symptom, run.stdout)
        else:
            self.assertEqual(run.returncode, 0, run.stdout)

    def mutate(self, old, new):
        self.assertEqual(SOURCE.count(old), 1)
        return SOURCE.replace(old, new, 1)

    def test_real_lifecycle_and_work(self):
        self.run_harness(SOURCE, 'real')

    def test_ordinary_linear_scan_is_rejected(self):
        indexed = '''    auto it = surfaces_by_offset_.find(offset);
    if (it == surfaces_by_offset_.end() || it->second->releasing) return kIOReturnBadArgument;
    SurfaceBlock& b = *it->second;'''
        linear = '''    auto it = std::find_if(surfaces_.begin(), surfaces_.end(), [&](const auto& e) {
      return e.second.offset == offset && !e.second.making && !e.second.releasing;
    });
    if (it == surfaces_.end()) return kIOReturnBadArgument;
    SurfaceBlock& b = it->second;'''
        self.run_harness(self.mutate(indexed, linear), 'linear',
                         'ordinary drops must not scan live surfaces', work_only=True)

    def test_missing_publication_is_rejected(self):
        self.run_harness(self.mutate('    surfaces_by_offset_.emplace(offset, &b);', ''),
                         'unpublished', 'accepted pages must be indexed')

    def test_early_publication_is_rejected(self):
        source = self.mutate('    surfaces_by_offset_.emplace(offset, &b);', '')
        old = '    b.surface = surface;'
        self.assertEqual(source.count(old), 1)
        source = source.replace(old, old + '\n    surfaces_by_offset_.emplace(offset, &b);', 1)
        self.run_harness(source, 'early', 'unanswered pages must not publish offset')

    def test_dangling_offset_is_rejected(self):
        self.run_harness(self.mutate('        surfaces_by_offset_.erase(offset);', ''),
                         'dangling', 'released offset must leave index before reuse')

    def test_dangling_write_list_is_rejected(self):
        self.run_harness(self.mutate('        surface_writes_.forget(surfaces_.at(surface).writes);', ''),
                         'writes', 'heap-use-after-free')


if __name__ == '__main__':
    unittest.main(verbosity=2)
