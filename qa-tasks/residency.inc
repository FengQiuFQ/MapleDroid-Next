// SPDX-License-Identifier: GPL-3.0-or-later
// Diagnostics for the V2505A measurement branch only.
#include <chrono>
namespace idroid::shm {
namespace {
struct Count { int pages, resident; };

Count count_full_pages(QaRange range) {
  const uintptr_t begin = reinterpret_cast<uintptr_t>(range.start);
  const uintptr_t lo = (begin + g_page - 1) & ~(g_page - 1);
  const uintptr_t hi = (begin + range.size) & ~(g_page - 1);
  if (!begin || hi <= lo) return {-1, -1};
  Count c{static_cast<int>((hi - lo) / g_page), 0};
  unsigned char bits[1024];
  for (uintptr_t at = lo; at < hi;) {
    const size_t left = (hi - at) / g_page;
    const size_t n = left < sizeof bits ? left : sizeof bits;
    if (mincore(reinterpret_cast<void*>(at), n * g_page, bits)) return {c.pages, -1};
    for (size_t i = 0; i < n; ++i) c.resident += bits[i] & 1;
    at += n * g_page;
  }
  return c;
}
}  // namespace

// Existing PID 1 pressure poll only, at most once per second; no worker or new timer.
void qa_count(QaRange table, QaRange tasks) {
  static std::atomic<unsigned> samples{0};
  if (samples.load() >= 48 || samples.fetch_add(1) >= 48) return;
  const int saved = errno;
  using namespace std::chrono;
  const auto start = steady_clock::now();
  const auto stamp = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
  const Count header = count_full_pages({g_base, g_page});
  const Count tail = count_full_pages({g_base + kArenaSize - g_page, g_page});
  const Count p = count_full_pages(table);
  const Count r = count_full_pages(tasks);
  const auto us = duration_cast<microseconds>(steady_clock::now() - start).count();
  logf("qa.tables %lld %zu %d %d %d %d %d %d %lld",
       static_cast<long long>(stamp), g_page, header.resident, tail.resident, p.pages,
       p.resident, r.pages, r.resident, static_cast<long long>(us));
  errno = saved;
}
}  // namespace idroid::shm
