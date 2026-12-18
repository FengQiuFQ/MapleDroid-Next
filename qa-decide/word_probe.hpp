// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Experimental observation only: no instruction bytes, addresses or per-word timers are logged.
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>
#include <vector>
namespace idroid { void logf(const char*, ...); }
namespace idroid::qa {
struct WordGeometry {
  uint64_t pages = 0, full_bytes = 0, span_bytes = 0, full_host_pages = 0, span_host_pages = 0;
  bool valid = true;
};
inline WordGeometry word_geometry(const std::vector<std::pair<uint64_t, uint32_t>>& words, long host) {
  WordGeometry g;
  if (host <= 0 || 16384 % host) { g.valid = false; return g; }
  for (size_t i = 0; i < words.size();) {
    const uint64_t first = words[i].first, page = first / 16384;
    size_t j = i + 1;
    while (j < words.size() && words[j].first / 16384 == page) ++j;
    const uint64_t last = words[j - 1].first;
    if (last < first || (first & 3) || (last & 3) || (i && words[i - 1].first > first)) {
      g.valid = false; return g;
    }
    ++g.pages;
    g.full_bytes += 16384;
    g.span_bytes += last - first + 4;
    g.full_host_pages += 16384 / host;
    g.span_host_pages += (last + 3) / host - first / host + 1;
    i = j;
  }
  return g;
}
struct WordSpanProbe {
  const std::vector<std::pair<uint64_t, uint32_t>>& words;
  bool enabled = false, usage_valid = false;
  long host_page = -1;
  int64_t wall0 = -1, cpu0 = -1;
  rusage usage0{};
  static int64_t ns(clockid_t clock) {
    timespec t{};
    if (clock_gettime(clock, &t)) return -1;
    return static_cast<int64_t>(t.tv_sec) * 1000000000LL + t.tv_nsec;
  }
  explicit WordSpanProbe(const std::vector<std::pair<uint64_t, uint32_t>>& w) : words(w) {
    const int saved = errno;
    const char* flag = getenv("IDROID_QA_WORDSPAN");
    enabled = flag && strcmp(flag, "1") == 0;
    if (enabled && !words.empty()) {
      host_page = sysconf(_SC_PAGESIZE);
      usage_valid = getrusage(RUSAGE_THREAD, &usage0) == 0;
      wall0 = ns(CLOCK_MONOTONIC);
      cpu0 = ns(CLOCK_THREAD_CPUTIME_ID);
    }
    errno = saved;
  }
  ~WordSpanProbe() {
    if (!enabled) return;
    const int saved = errno;
    int64_t cpu1 = -1, wall1 = -1, minor = -1, major = -1;
    WordGeometry shape;
    if (!words.empty()) {
      cpu1 = ns(CLOCK_THREAD_CPUTIME_ID);
      wall1 = ns(CLOCK_MONOTONIC);
      rusage end{};
      if (getrusage(RUSAGE_THREAD, &end) == 0 && usage_valid) {
        if (end.ru_minflt >= usage0.ru_minflt) minor = end.ru_minflt - usage0.ru_minflt;
        if (end.ru_majflt >= usage0.ru_majflt) major = end.ru_majflt - usage0.ru_majflt;
      }
      // Geometry is computed after every end timestamp: none of this traversal is timed.
      shape = word_geometry(words, host_page);
    }
    const int64_t cpu = cpu0 < 0 || cpu1 < cpu0 ? -1 : cpu1 - cpu0;
    const int64_t wall = wall0 < 0 || wall1 < wall0 ? -1 : wall1 - wall0;
    logf("qa.wordspan schema=1 pid=%d tid=%ld hit=%d words=%llu guest_pages=%llu host_page=%ld full_bytes=%llu span_bytes=%llu full_host_pages=%llu span_host_pages=%llu geometry_ok=%d begin_ns=%lld end_ns=%lld cpu_ns=%lld wall_ns=%lld minflt=%lld majflt=%lld",
         getpid(), syscall(SYS_gettid), words.empty() ? 0 : 1,
         static_cast<unsigned long long>(words.size()), static_cast<unsigned long long>(shape.pages), host_page,
         static_cast<unsigned long long>(shape.full_bytes), static_cast<unsigned long long>(shape.span_bytes),
         static_cast<unsigned long long>(shape.full_host_pages), static_cast<unsigned long long>(shape.span_host_pages),
         shape.valid ? 1 : 0, static_cast<long long>(wall0), static_cast<long long>(wall1),
         static_cast<long long>(cpu), static_cast<long long>(wall), static_cast<long long>(minor), static_cast<long long>(major));
    errno = saved;
  }
};
}  // namespace idroid::qa
