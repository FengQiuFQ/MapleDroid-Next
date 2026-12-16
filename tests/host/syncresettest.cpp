// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the inherited tables directly, without production test hooks.
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>

#include "../../kernel/bsd.cpp"
#include "../../kernel/loader.cpp"
#include "../../kernel/signals.cpp"

static int aio_resets, fork_resets;
void idroid::bsd_aio::reset() { ++aio_resets; }
void idroid::memobj::reset_lock_after_fork() { ++fork_resets; }

using namespace idroid::trap;

// Record the bytes the loader would dirty, independent of the host page size.
static std::vector<std::pair<uint64_t, size_t>> writes;
bool idroid::vm::write_code(uint64_t addr, const void* bytes, size_t n) {
  writes.emplace_back(addr, n);
  memcpy(reinterpret_cast<void*>(addr), bytes, n);
  return true;
}
void idroid::fatal(const char*, ...) { std::abort(); }

static void check_cache_writes() {
  constexpr size_t page = idroid::vm::kPage;
  alignas(page) static uint8_t data[2 * page];
  static uint8_t expected[sizeof data];
  memset(data, 0x5a, sizeof data);
  memcpy(expected, data, sizeof data);
  const auto base = reinterpret_cast<uint64_t>(data);
  std::vector<std::pair<uint64_t, uint32_t>> patches{
      {base + page, 3}, {base + page - 4, 2}, {base + page - 16, 1}};
  for (auto [addr, word] : patches) memcpy(expected + (addr - base), &word, sizeof word);
  idroid::loader::patch_pages_words(patches);
  assert(!memcmp(data, expected, sizeof data));
  assert(writes.size() == 2);
  assert(writes[0].first == base + page - 16 && writes[0].second == 16);
  assert(writes[1].first == base + page && writes[1].second == 4);
}

// A store of the same value still makes a private copy after fork. Protect
// only pages wholly inside tables that need no writes; leave adjacent globals alone.
static void protect_tables(int prot) {
  const auto page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  auto protect = [&](auto& table) {
    const auto begin = reinterpret_cast<uintptr_t>(&table);
    const auto lo = (begin + page - 1) / page * page;
    const auto hi = (begin + sizeof table) / page * page;
    if (lo < hi && mprotect(reinterpret_cast<void*>(lo), hi - lo, prot)) std::abort();
  };
  protect(g_mutex_grants);
  protect(g_rw_queues);
  protect(idroid::g_live);
  protect(idroid::loader::g_known);
}

static void check_reset() {
  assert(!g_rw_lock);
  for (auto& g : g_mutex_grants) assert(!g.addr && !g.grants);
  for (auto& q : g_rw_queues) {
    assert(!q.addr && !q.used_at && !q.first[0] && !q.first[1] && !q.in_use());
    assert(q.next_seq == kRwsS && q.last_seq == kRwsS && q.last_unlock_seq == kRwlI);
  }
}

int main() {
  using namespace idroid::loader;
  check_cache_writes();
  auto register_paths = [] {
    for (uint64_t i = 0; i < 16; ++i) register_file(1, i, "/inherited/path");
  };
  register_paths();
  idroid::ThreadHost self{}, peer{};
  idroid::g_tls_th = &self;
  idroid::g_live[1] = &self;
  protect_tables(PROT_READ);
  reset_sync(true);
  idroid::threads_retired_reset();
  protect_tables(PROT_READ | PROT_WRITE);
  idroid::g_live[idroid::kMaxLive - 1] = &peer;
  idroid::g_retired_lock = 1;

  // A posted grant belongs to the parent, not the child using the same address.
  constexpr uint64_t addr = 0x4010;
  if (psynch_mutexdrop(addr).err) std::abort();
  // A fork can catch an update in progress. An address alone isn't a live bit.
  g_mutex_grants[0].grants = 5;
  g_mutex_grants[kMutexSlots - 1].addr = 1;
  RwWaiter waiter;
  g_rw_queues[0].first[1] = &waiter;
  g_rw_queues[1].prepost_count = 1;
  g_rw_queues[2].used_at = 123;
  g_rw_queues[3].next_seq = 0;
  g_rw_queues[kRwQueues - 1].addr = 3;
  g_rw_lock = 1;
  pid_t child = fork();
  if (child < 0) std::abort();
  if (!child) {
    // Re-registering identical files after exec must not dirty the inherited pages.
    g_nknown = 0;
    protect_tables(PROT_READ);
    register_paths();
    protect_tables(PROT_READ | PROT_WRITE);
    assert(g_nknown == 16 && !strcmp(known_path(1, 15), "/inherited/path"));
    g_nknown = 0;
    register_file(1, 0, "/new");
    register_file(2, 1, "/inherited/path");
    assert(!strcmp(known_path(1, 0), "/new") && known_path(2, 1));
    assert(!known_path(1, 1) && !known_path(1, 2));
    idroid::threads_retired_reset();
    assert(!idroid::g_retired_lock && idroid::g_live[1] == &self);
    assert(!idroid::g_live[idroid::kMaxLive - 1]);
    idroid::g_tls_th = nullptr;
    idroid::threads_retired_reset();
    assert(!idroid::g_live[1]);
    reset_sync(true);
    check_reset();
    assert(aio_resets == 2 && fork_resets == 2);
    if (psynch_mutexdrop(addr).err || mutex_slot(addr)->grants != 1) std::abort();
    _exit(0);
  }
  int status;
  if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) std::abort();
  assert(g_nknown == 16 && !strcmp(known_path(1, 0), "/inherited/path"));
  assert(idroid::g_retired_lock == 1 && idroid::g_live[idroid::kMaxLive - 1] == &peer);
  assert(g_rw_lock == 1 && g_rw_queues[0].first[1] == &waiter && g_mutex_grants[0].grants == 5);
  if (mutex_slot(addr)->grants != 1 || psynch_mutexwait(addr).err || mutex_slot(addr)->grants) std::abort();
  reset_sync(false);
  check_reset();
  assert(aio_resets == 2 && fork_resets == 1);
  puts("psynch and live threads: clean pages untouched, child reset, parent intact, psynch exec cleared");
}
