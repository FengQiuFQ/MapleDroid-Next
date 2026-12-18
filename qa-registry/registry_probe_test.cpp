// SPDX-License-Identifier: GPL-3.0-or-later
// Only this test binary counts calls. The experimental kernels have no such counters.
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "registry_probe.hpp"
static std::vector<clockid_t> clocks;
static std::vector<std::string> logs;
static bool fail_cpu;
extern "C" int __wrap_clock_gettime(clockid_t clock, timespec* t) {
  clocks.push_back(clock);
  errno = EIO;
  if (fail_cpu && clock == CLOCK_THREAD_CPUTIME_ID) return -1;
  t->tv_sec = 0;
  t->tv_nsec = clocks.size() * 1000;
  return 0;
}
void idroid::logf(const char* format, ...) {
  char buf[1024];
  va_list a; va_start(a, format); vsnprintf(buf, sizeof buf, format, a); va_end(a);
  logs.emplace_back(buf);
  errno = EBADF;
}
static void reset() { clocks.clear(); logs.clear(); fail_cpu = false; }
int main() {
  for (const char* flag : {static_cast<const char*>(nullptr), "0", "yes"}) {
    reset(); if (flag) setenv("IDROID_QA_REGISTRY", flag, 1); else unsetenv("IDROID_QA_REGISTRY");
    errno = E2BIG;
    { idroid::qa::RegistryFirstLoad p; p.bytes = 42; assert(errno == E2BIG); }
    assert(errno == E2BIG && clocks.empty() && logs.empty());
  }
  setenv("IDROID_QA_REGISTRY", "1", 1);
  for (long long bytes : {-1LL, 0LL, 65537LL, 4000000LL}) {
    reset(); errno = ENOTTY;
    { idroid::qa::RegistryFirstLoad p; assert(errno == ENOTTY); p.bytes = bytes; }
    assert(errno == ENOTTY);
    assert((clocks == std::vector<clockid_t>{CLOCK_MONOTONIC, CLOCK_THREAD_CPUTIME_ID,
                                           CLOCK_THREAD_CPUTIME_ID, CLOCK_MONOTONIC}));
    assert(logs.size() == 1);
    assert(logs[0].find("bytes=" + std::to_string(bytes)) != std::string::npos);
    assert(logs[0].find("cpu_ns=1000 wall_ns=3000") != std::string::npos);
    assert(logs[0].find(bytes < 0 ? "opened=0" : "opened=1") != std::string::npos);
  }
  reset(); fail_cpu = true; errno = EBUSY;
  { idroid::qa::RegistryFirstLoad p; p.bytes = 4; }
  assert(errno == EBUSY && clocks.size() == 4 && logs.size() == 1);
  assert(logs[0].find("cpu_ns=-1") != std::string::npos);
  puts("registry probe: disabled=0 clocks; enabled=4 clocks per complete load; byte size independent; failures unknown; errno preserved");
}
