// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace idroid::iosurface {

// Kept in the zeroed shared table, under its lock. One link per surface slot,
// in address order. Slot numbers are one-based, with zero denoting the head
// of the list when indexing next[] and the end when reading a link.
// The shared lock can be recovered after the owner dies. Publish a chain
// change with one store, never by moving several live entries in place.
template <uint32_t Capacity>
struct SurfaceRam {
  std::atomic<uint32_t> next[Capacity + 1];

  // The caller has already claimed slot i. Keep the lowest fitting offset.
  template <class Surface>
  bool place(Surface (&slots)[Capacity], uint32_t i, uint64_t size) {
    auto& s = slots[i];
    uint32_t prev = 0;
    uint64_t from = 0;
    uint32_t cur;
    while ((cur = next[prev].load(std::memory_order_acquire))) {
      const auto& span = slots[cur - 1];
      if (span.ram_at >= from && span.ram_at - from >= s.ram_len) break;
      from = span.ram_at + span.ram_len;
      prev = cur;
    }
    if (from > size || s.ram_len > size - from) return false;
    s.ram_at = from;
    next[i + 1].store(cur, std::memory_order_relaxed);
    next[prev].store(i + 1, std::memory_order_release);
    return true;
  }

  // Only once the host has retired the surface. Unlink it before making
  // the slot available to another creator, even if the owner dies here.
  bool remove(uint32_t i) {
    uint32_t prev = 0;
    for (;;) {
      uint32_t cur = next[prev].load(std::memory_order_acquire);
      if (!cur) return false;
      if (cur == i + 1) {
        next[prev].exchange(next[cur].load(std::memory_order_relaxed), std::memory_order_acq_rel);
        return true;
      }
      prev = cur;
    }
  }
};

}  // namespace idroid::iosurface
