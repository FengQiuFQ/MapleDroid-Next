// SPDX-License-Identifier: GPL-3.0-or-later

// Replay shared IOSurface RAM placement against the scan-and-sort algorithm.
// Pass --bench to time one placement and final release at fixed occupancy.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#include "../../kernel/iosurface.h"
#include "../../kernel/surface_ram.h"
#include "../../kernel/surface_slots.h"

namespace {
constexpr uint32_t capacity = 4096;
constexpr uint64_t page = 16384;

struct Slot {
  bool used;
  uint32_t id;
  int32_t refs;
  idroid::iosurface::Props props;
  bool in_ram, dying, on_gpu;
  uint64_t ram_at, ram_len;
};
Slot slots[capacity];
idroid::iosurface::SurfaceRam<capacity> ram;

void require(bool ok) {
  if (!ok) std::abort();
}

bool reference(uint64_t len, uint64_t size, uint64_t* at) {
  static thread_local std::vector<std::pair<uint64_t, uint64_t>> taken;
  taken.clear();
  for (const auto& s : slots)
    if (s.used && s.in_ram) taken.emplace_back(s.ram_at, s.ram_len);
  std::sort(taken.begin(), taken.end());
  uint64_t from = 0;
  for (const auto& [start, bytes] : taken) {
    if (start >= from && start - from >= len) break;
    if (start + bytes > from) from = start + bytes;
  }
  if (from > size || len > size - from) return false;
  *at = from;
  return true;
}

void check_slots() {
  idroid::iosurface::SurfaceSlots<capacity> hints{};
  auto add = [&](uint32_t i, uint32_t id) {
    require(hints.available(slots) == i);
    slots[i] = {};
    slots[i].used = true;
    slots[i].id = id;
    hints.added(i, id);
    require(hints.find(slots, id) == &slots[i]);
  };
  for (uint32_t i = 0; i < capacity; ++i) add(i, i + 1);
  require(hints.available(slots) == capacity);
  slots[1].dying = true;
  require(!hints.find(slots, 2) && hints.available(slots) == capacity);
  hints.release(slots, 91);
  hints.release(slots, 13);
  add(13, capacity + 1);
  require(hints.find(slots, 1) == &slots[0]);  // same index, different IDs
  require(!hints.find(slots, 14));           // reused slot, stale ID
  add(91, UINT32_MAX);
  slots[10].used = false;                   // missing release hint
  add(10, capacity + 2);
  require(!hints.find(slots, 2));
  hints.wrapped = true;
  hints.release(slots, 13);
  add(13, 3 + capacity * 2);
  slots[13].id = 3;
  hints.added(13, 3);
  require(hints.find(slots, 3) == &slots[2]);  // wrap preserves first match
  for (auto& s : slots) s = {};
}

void differential() {
  std::mt19937 rng(716);
  for (unsigned step = 0; step < 20000; ++step) {
    uint32_t i = rng() % 512;
    Slot& s = slots[i];
    if (s.used) {
      if (s.in_ram && !s.dying && rng() % 2) {
        s.dying = true;  // until a later visit confirms GPU retirement
        continue;
      }
      if (s.in_ram) require(ram.remove(i));
      s.used = false;
      continue;
    }
    uint64_t len = page * (2 + rng() % 48);
    uint64_t size = page * (2048 + rng() % 2048);
    uint64_t expected = 0;
    bool fits = reference(len, size, &expected);
    s = {};
    s.used = true;
    s.ram_len = len;
    s.in_ram = ram.place(slots, i, size);
    require(fits == s.in_ram && (!fits || expected == s.ram_at));
  }
  for (uint32_t i = 0; i < capacity; ++i) {
    if (slots[i].used && slots[i].in_ram) require(ram.remove(i));
    slots[i] = {};
  }
  // Reverse slot order, fill to the last byte and reuse a middle hole.
  for (uint32_t i = 0; i < capacity; ++i) {
    uint32_t j = capacity - i - 1;
    slots[j].ram_len = 2 * page;
    require(ram.place(slots, j, 2 * capacity * page) && slots[j].ram_at == i * 2 * page);
  }
  require(ram.remove(91) && !ram.remove(91));
  slots[91].ram_len++;
  require(!ram.place(slots, 91, 2 * capacity * page));
  slots[91].ram_len--;
  require(ram.place(slots, 91, 2 * capacity * page) && slots[91].ram_at == (capacity - 92) * 2 * page);
}

// Time only free-slot selection and one live ID lookup. Keep a dense
// prefix and rotate the queried ID. Do not include GPU or mapping time.
void bench_slots() {
  idroid::iosurface::SurfaceSlots<capacity> hints{};
  unsigned filled = 0;
  for (unsigned n : {1u, 32u, 256u, 1024u, 4095u}) {
    while (filled < n) {
      slots[filled].used = true;
      slots[filled].id = filled + 1;
      hints.added(filled, filled + 1);
      ++filled;
    }
    constexpr unsigned loops = 20000;
    for (bool old : {true, false, false, true}) {
      auto start = std::chrono::steady_clock::now();
      for (unsigned j = 0; j < loops; ++j) {
        const unsigned id = 1 + (j * 197) % n;
        asm volatile("" ::: "memory");
        unsigned free = 0;
        const Slot* match = nullptr;
        if (old) {
          while (free < capacity && slots[free].used) ++free;
          for (const auto& s : slots) {
            if (s.used && !s.dying && s.id == id) {
              match = &s;
              break;
            }
          }
        } else {
          free = hints.available(slots);
          match = hints.find(slots, id);
        }
        require(free == n && match == &slots[id - 1]);
      }
      double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      printf("%u,%s,%u,%.2f\n", n, old ? "linear" : "hint", loops, ns / loops);
    }
  }
}

void bench() {
  constexpr uint64_t size = 1ull << 30;
  constexpr unsigned loops = 1000;
  unsigned filled = 0;
  for (unsigned n : {0u, 32u, 256u, 1024u, 4095u}) {
    while (filled < n) {
      auto& s = slots[filled];
      s = {};
      s.used = s.in_ram = true;
      s.ram_len = page * (2 + filled % 19);
      require(ram.place(slots, filled, size));
      ++filled;
    }
    auto& s = slots[n];
    s.ram_len = page * 4;
    uint64_t expected = 0;
    require(reference(s.ram_len, size, &expected));
    for (bool old : {true, false, false, true}) {
      auto start = std::chrono::steady_clock::now();
      for (unsigned j = 0; j < loops; ++j) {
        if (old) {
          require(reference(s.ram_len, size, &s.ram_at) && s.ram_at == expected);
          s.used = s.in_ram = s.dying = true;
          s.id = n + 1;
          for (auto& slot : slots)
            if (slot.used && slot.dying && slot.id == n + 1) slot.used = false;
        } else {
          s.used = s.in_ram = s.dying = true;
          s.id = n + 1;
          require(ram.place(slots, n, size) && s.ram_at == expected);
          require(ram.remove(n));
          s.used = false;
        }
      }
      double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      printf("%u,%s,%u,%.2f\n", n, old ? "scan" : "index", loops, ns / loops);
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && !strcmp(argv[1], "--bench-slots")) {
    bench_slots();
    return 0;
  }
  if (argc == 2 && !strcmp(argv[1], "--bench")) {
    bench();
    return 0;
  }
  check_slots();
  differential();
  puts("surface RAM: first fit, deferred retirement, file fallback and slot reuse passed");
}
