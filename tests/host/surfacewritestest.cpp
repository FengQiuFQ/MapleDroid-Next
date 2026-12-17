// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gpu/host/surface_writes.hpp"

#include <cassert>
#include <map>
#include <random>

int main() {
  using List = idroid::SurfaceWrites::List;
  idroid::SurfaceWrites index;
  std::map<unsigned, List> actual, expected, snapshots;
  // Two queues, duplicate reports, later work during a CPU download.
  auto& a = actual[0];
  index.add(a, 1, 9);
  index.add(a, 1, 9);
  index.add(a, 2, 7);
  auto old = a;
  index.add(a, 1, 10);
  index.retire(1, 9);
  assert((a == List{{2, 7}, {1, 10}}));
  index.downloaded(a, old);
  assert((a == List{{1, 10}}));
  index.retire(1, 10);
  assert(a.empty());
  // Compare each operation with the unindexed scan, including reused IDs.
  expected[0] = {};
  std::mt19937 random(402);
  for (unsigned step = 0; step < 20000; ++step) {
    unsigned id = random() % 32, queue = random() % 137;
    uint64_t seq = random() % 50;
    auto& list = actual[id];
    auto& reference = expected[id];
    switch (random() % 7) {
      case 0:
        index.forget(list);
        actual.erase(id);
        expected.erase(id);
        snapshots.erase(id);
        break;
      case 1:
        snapshots[id] = list;
        break;
      case 2: {
        const auto& copy = snapshots[id];
        index.downloaded(list, copy);
        reference.erase(std::remove_if(reference.begin(), reference.end(), [&](auto w) {
          return std::find(copy.begin(), copy.end(), w) != copy.end();
        }), reference.end());
        break;
      }
      case 3:
        index.retire(queue, seq);
        for (auto& item : expected) {
          auto& v = item.second;
          v.erase(std::remove_if(v.begin(), v.end(), [&](auto w) {
            return w.first == queue && w.second <= seq;
          }), v.end());
        }
        break;
      default:
        index.add(list, queue, seq);
        reference.emplace_back(queue, seq);
    }
    assert(actual == expected);
  }
  for (auto& item : actual) index.forget(item.second);
  actual.clear();
  for (unsigned q = 0; q < 137; ++q) index.retire(q, UINT64_MAX);
}
