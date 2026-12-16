// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <algorithm>
#include <cstddef>

namespace idroid::memobj {

// Under the table lock, slots [1, first) are known to be in use. Slot zero
// is reserved and a zeroed shared arena starts the search at one.
struct EntrySlots {
  int first;

  template <typename Entry, size_t N>
  int insert(Entry (&entries)[N], const Entry& entry) {
    for (int i = std::max(first, 1); i < static_cast<int>(N); ++i) {
      if (entries[i].used) continue;
      // A maps scan may still hold the previous occupant's generation.
      const auto generation = entries[i].gen;
      entries[i] = entry;
      entries[i].gen = generation + 1;
      first = i + 1;
      return i;
    }
    return -1;
  }

  template <typename Entry, size_t N>
  void release(Entry (&entries)[N], int i) {
    first = std::min(first, i);
    entries[i].used = false;
  }
};

}  // namespace idroid::memobj
