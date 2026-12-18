// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// QA only: one measurement of the naturally reached first registry load.
// No parser callbacks, object counters, content, extra threads or periodic sampling.
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/syscall.h>
#include <unistd.h>

namespace idroid { void logf(const char*, ...); }
namespace idroid::qa {
struct RegistryFirstLoad {
  bool enabled = false;
  int64_t begin_wall = -1, begin_cpu = -1;
  int64_t bytes = -1;  // Actual bytes retained from read(), unknown if open failed.

  static int64_t ns(clockid_t clock) {
    timespec t{};
    if (clock_gettime(clock, &t) != 0) return -1;
    return static_cast<int64_t>(t.tv_sec) * 1000000000LL + t.tv_nsec;
  }

  RegistryFirstLoad() {
    const int saved = errno;
    const char* flag = getenv("IDROID_QA_REGISTRY");
    enabled = flag && strcmp(flag, "1") == 0;
    if (enabled) {
      begin_wall = ns(CLOCK_MONOTONIC);
      begin_cpu = ns(CLOCK_THREAD_CPUTIME_ID);
    }
    errno = saved;
  }

  ~RegistryFirstLoad() {
    if (!enabled) return;
    const int saved = errno;
    const int64_t end_cpu = ns(CLOCK_THREAD_CPUTIME_ID);
    const int64_t end_wall = ns(CLOCK_MONOTONIC);
    const int64_t cpu = begin_cpu < 0 || end_cpu < begin_cpu ? -1 : end_cpu - begin_cpu;
    const int64_t wall = begin_wall < 0 || end_wall < begin_wall ? -1 : end_wall - begin_wall;
    // Formatting, pid/tid queries and log I/O follow both end timestamps.
    logf("qa.registry schema=2 pid=%d tid=%ld begin_ns=%lld end_ns=%lld bytes=%lld cpu_ns=%lld wall_ns=%lld opened=%d scope=first_load",
         getpid(), syscall(SYS_gettid), static_cast<long long>(begin_wall),
         static_cast<long long>(end_wall), static_cast<long long>(bytes),
         static_cast<long long>(cpu), static_cast<long long>(wall), bytes >= 0 ? 1 : 0);
    errno = saved;
  }
};
}  // namespace idroid::qa
