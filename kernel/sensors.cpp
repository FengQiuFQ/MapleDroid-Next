// SPDX-License-Identifier: GPL-3.0-or-later

#include "sensors.h"

#include <atomic>
#include <cmath>
#include <ctime>
#include <new>

#include "log.h"
#include "shm.h"
#include "signals.h"

namespace idroid::sensors {
namespace {

struct Shared {
  shm::Lock lock;
  std::atomic<uint32_t> fix_generation{0};
  std::atomic<uint32_t> fix_wake{0};
  Fix fix{};
  LineReport line{};
  uint32_t line_generation = 0;
  int64_t fix_at_ns = 0;  // CLOCK_BOOTTIME, when Android made the fix
};
Shared* g_shared = nullptr;

int64_t boottime_ns() {
  timespec ts;
  clock_gettime(CLOCK_BOOTTIME, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

}  // namespace

void init() { g_shared = new (shm::alloc(sizeof(Shared))) Shared(); }

// The socket has a single ordered writer. Two missed 2 s ownership checks
// plus scheduling slack invalidate the lease, including across suspend.
static bool current(int64_t stamp, int64_t now) {
  return stamp > 0 && stamp <= now && now - stamp < IDROID_LINE_LEASE_MS;
}

void report_line(const LineReport& report) {
  if (!g_shared) return;
  shm::Hold hold(g_shared->lock);
  auto& last = g_shared->line;
  const int64_t now = boottime_ns() / 1000000;
  if (!current(report.checked_ms, now) || !idroid_valid_line(report.line)) {
    last = {};  // Unknown, expired, malformed or disconnected. Never infer no SIM.
    return;
  }
  if (last.line.generation != report.line.generation || !current(last.checked_ms, now)) {
    if (++g_shared->line_generation == 0) ++g_shared->line_generation;
  }
  last = report;
}

bool active_line(IDroidCellularSample* out) {
  *out = {};
  if (!g_shared) return false;
  shm::Hold hold(g_shared->lock);
  const auto& last = g_shared->line;
  const int64_t now = boottime_ns();
  if (!current(last.checked_ms, now / 1000000)) return false;
  out->line = last.line;
  out->line.generation = g_shared->line_generation;
  out->remaining_ns = IDROID_LINE_LEASE_MS * 1000000LL - (now - last.checked_ms * 1000000);
  return true;
}

void report_location(const Report& r) {
  const Fix& f = r.fix;
  const int64_t now = boottime_ns();
  // A fix from the future (no such clock) counts as made now.
  const int64_t at = r.boottime_ns > 0 && r.boottime_ns <= now ? r.boottime_ns : now;
  if (!g_shared || !std::isfinite(f.latitude) || !std::isfinite(f.longitude) || f.latitude < -90 ||
      f.latitude > 90 || f.longitude < -180 || f.longitude > 180 || !(f.horizontal_accuracy > 0))
    return;
  bool first;
  {
    shm::Hold hold(g_shared->lock);
    first = g_shared->fix_generation.load(std::memory_order_relaxed) == 0;
    // Providers (GPS and the network's, before the fused one) may deliver out of the order
    // they made their fixes in: an older one never moves the phone back to where it was.
    if (!first && at < g_shared->fix_at_ns) return;
    g_shared->fix = f;
    g_shared->fix_at_ns = at;
    g_shared->fix_generation.fetch_add(1, std::memory_order_release);
  }
  shm::wake_all(&g_shared->fix_wake);
  // Never log coordinates; only note when the first fix arrives.
  if (first) logf("ikernel: location: first fix (accuracy %.0f m)", f.horizontal_accuracy);
}

bool location(Fix* out, uint32_t* generation, int64_t* age_ms) {
  if (!g_shared) return false;
  shm::Hold hold(g_shared->lock);
  const uint32_t g = g_shared->fix_generation.load(std::memory_order_relaxed);
  if (g == 0) return false;
  *out = g_shared->fix;
  *generation = g;
  const int64_t age = boottime_ns() - g_shared->fix_at_ns;
  *age_ms = age > 0 ? age / 1000000 : 0;
  return true;
}

bool wait_location(uint32_t seen_generation, int timeout_ms, Fix* out, uint32_t* generation,
                   int64_t* age_ms, ThreadHost* th) {
  if (!g_shared) return false;
  if (timeout_ms != 0) {
    auto* word = &g_shared->fix_wake;
    if (th) __atomic_store_n(&th->location_wait, word, __ATOMIC_RELEASE);
    const int64_t deadline = timeout_ms < 0 ? -1 : boottime_ns() + int64_t{timeout_ms} * 1000000;
    for (;;) {
      // A signal for another reader changes the shared sequence too. Recheck
      // our own predicates after each wake without extending a finite timeout.
      const uint32_t seq = word->load(std::memory_order_acquire);
      const uint32_t cur = g_shared->fix_generation.load(std::memory_order_acquire);
      if ((cur != 0 && cur != seen_generation) || (th && guest_signal_has_pending(th))) break;
      const int64_t left = deadline < 0 ? -1 : deadline - boottime_ns();
      if (deadline >= 0 && left <= 0) break;
      bool interrupted = false;
      if (!shm::wait(word, seq, left, &interrupted) || interrupted) break;
    }
    if (th) __atomic_store_n(&th->location_wait, nullptr, __ATOMIC_RELEASE);
  }
  shm::Hold hold(g_shared->lock);
  const uint32_t g = g_shared->fix_generation.load(std::memory_order_relaxed);
  if (g == 0 || g == seen_generation) return false;
  *out = g_shared->fix;
  *generation = g;
  const int64_t age = boottime_ns() - g_shared->fix_at_ns;
  *age_ms = age > 0 ? age / 1000000 : 0;
  return true;
}

}  // namespace idroid::sensors
