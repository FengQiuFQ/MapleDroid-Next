// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace idroid::iosurface {

// Shared, zero-initialized hints under the surface table lock. A hit never
// substitutes for checking the actual slot: another process may have retired
// the surface and reused the slot, or died before updating a hint.
template <uint32_t Capacity>
struct SurfaceSlots {
  static_assert(Capacity > 0 && Capacity <= UINT16_MAX);
  uint16_t recent[Capacity];
  uint32_t first_free;
  bool wrapped;

  template <class Surface>
  uint32_t available(const Surface (&slots)[Capacity]) const {
    for (uint32_t i = first_free; i < Capacity; ++i)
      if (!slots[i].used) return i;
    // Recover a stale cursor even if a releasing process died under the lock.
    for (uint32_t i = 0; i < first_free; ++i)
      if (!slots[i].used) return i;
    return Capacity;
  }

  void added(uint32_t i, uint32_t id) {
    first_free = i + 1;
    recent[id % Capacity] = static_cast<uint16_t>(i);
  }

  template <class Surface>
  void release(Surface (&slots)[Capacity], uint32_t i) {
    if (i < first_free) first_free = i;
    slots[i].used = false;
  }

  template <class Surface>
  Surface* find(Surface (&slots)[Capacity], uint32_t id) const {
    // After a full ID wrap preserve the original first-match rule, even
    // for an object still alive from the previous cycle.
    if (!wrapped) {
      auto& s = slots[recent[id % Capacity]];
      if (s.used && !s.dying && s.id == id) return &s;
    }
    for (auto& s : slots)
      if (s.used && !s.dying && s.id == id) return &s;
    return nullptr;
  }
};

}  // namespace idroid::iosurface
