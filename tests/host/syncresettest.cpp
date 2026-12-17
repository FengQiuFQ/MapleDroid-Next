// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the inherited tables directly, without production test hooks.
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <thread>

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
uint32_t idroid::g_log_mask;
void idroid::logf(const char*, ...) {}

// Compare the fused scan with the old two walks. Keep the last word at
// a guard page so an SVC without a successor cannot read past the segment.
static void check_dyld_scan() {
  using namespace idroid::loader;
  const size_t page = sysconf(_SC_PAGESIZE), len = 2 * page;
  int fd = static_cast<int>(syscall(SYS_memfd_create, "dyld-scan", 1));
  if (fd < 0 || ftruncate(fd, len + page)) std::abort();
  auto* w = static_cast<uint32_t*>(mmap(nullptr, len + page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0));
  close(fd);
  if (w == MAP_FAILED || mprotect(w + len / 4, page, PROT_NONE)) std::abort();
  const auto addr = reinterpret_cast<uint64_t>(w);
  constexpr uint32_t words[] = {
      kSvcInsn, 0xd65f03c0, kSvcInsn, 0xd65f0fff, kSvcInsn, 0xd65f0bff,
      kSvcInsn, 0x54000003, kSvcInsn, 0x54000002, kSvcInsn, 0xd53bd063,
      kSvcInsn, 0xd53bd042, kSvcInsn, kSvcInsn, 0xd65f03c0, kSvcInsn};
  for (size_t i = 0; i < len / 4; ++i) w[i] = words[i % (sizeof words / 4)];
  w[page / 4 - 1] = kSvcInsn;
  w[page / 4] = 0xd65f03c0;
  w[len / 4 - 1] = kSvcInsn;
  std::vector<uint32_t> expected(w, w + len / 4);
  for (auto& x : expected) {
    if ((x & 0xffffffe0u) == 0xd53bd060u) x = 0xaa1203e0u | (x & 31);
    else if ((x & kMrsTpidrMask) == kMrsTpidrEl0) x = kMovFromXzr | (x & 31);
  }
  std::vector<uint64_t> old, sites;
  for (size_t i = 0; i + 1 < expected.size(); ++i)
    if (expected[i] == kSvcInsn && is_safe_svc_next(expected[i + 1])) old.push_back(addr + i * 4);
  rewrite_text<true>(addr, len, &sites);
  assert(!old.empty() && sites == old && !memcmp(w, expected.data(), len));
  // Keep only complete pairs, including when the last return is truncated.
  // The original 2-page fixture can exceed the one-page trampoline budget.
  uint32_t pair[] = {kSvcInsn, 0xd65f03c0u};
  const auto pair_addr = reinterpret_cast<uint64_t>(pair);
  for (size_t n = 0; n <= sizeof pair; ++n) {
    std::vector<uint64_t> small;
    rewrite_text<true>(pair_addr, n, &small);
    if (n < sizeof pair) assert(small.empty());
    else assert(small.size() == 1 && small[0] == pair_addr);
  }
  // No section metadata can suppress a substitution on either path.
  memcpy(w, words, sizeof words);
  rewrite_tpidrro(addr, sizeof words);
  assert(!memcmp(w, expected.data(), sizeof words));
  printf("dyld scan: %zu file bytes, %zu sites match two passes, guard and short pairs ok\n", len, sites.size());
  munmap(w, len + page);
}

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
static size_t protect_pages(const void* table, size_t size, int prot) {
  const auto page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  const auto begin = reinterpret_cast<uintptr_t>(table);
  const auto lo = (begin + page - 1) / page * page;
  const auto hi = (begin + size) / page * page;
  if (lo >= hi) return 0;
  if (mprotect(reinterpret_cast<void*>(lo), hi - lo, prot)) std::abort();
  return (hi - lo) / page;
}

static void protect_tables(int prot) {
  auto protect = [&](auto& table) { protect_pages(&table, sizeof table, prot); };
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
  check_dyld_scan();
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
  // Inherit a full table, a repeated address and a lock held by a vanished thread.
  for (int i = 0; i < 512; ++i) ulock_waiter_enter(addr + 4 * i);
  uint64_t old = ulock_waiter_enter(addr);
  ulock_waiters_lock();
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
    // The active count follows the slots. Leave its final alignment unit writable.
    constexpr size_t slots = sizeof g_ulock_waiters - alignof(UlockWaiters);
    size_t pages = protect_pages(&g_ulock_waiters, slots, PROT_READ);
    reset_sync(true);
    protect_pages(&g_ulock_waiters, slots, PROT_READ | PROT_WRITE);
    dprintf(STDOUT_FILENO, "unfair lock reset: %zu read-only slot pages\n", pages);
    if (g_ulock_waiters_lock.load()) std::abort();
    uint64_t current = ulock_waiter_enter(addr);
    if (ulock_waiter_leave(addr, current) != 0) std::abort();
    check_reset();
    assert(aio_resets == 2 && fork_resets == 2);
    if (psynch_mutexdrop(addr).err || mutex_slot(addr)->grants != 1) std::abort();
    _exit(0);
  }
  int status;
  if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) std::abort();
  if (!g_ulock_waiters_lock.load()) std::abort();
  ulock_waiters_unlock();
  if (ulock_waiter_leave(addr, old) != 1) std::abort();
  assert(g_nknown == 16 && !strcmp(known_path(1, 0), "/inherited/path"));
  assert(idroid::g_retired_lock == 1 && idroid::g_live[idroid::kMaxLive - 1] == &peer);
  assert(g_rw_lock == 1 && g_rw_queues[0].first[1] == &waiter && g_mutex_grants[0].grants == 5);
  if (mutex_slot(addr)->grants != 1 || psynch_mutexwait(addr).err || mutex_slot(addr)->grants) std::abort();
  // Use a distinct held value to observe the first exchange by exec.
  // A forced unlock would change it directly to zero.
  g_ulock_waiters_lock.store(2);
  std::thread exec([] { reset_sync(false); });
  while (g_ulock_waiters_lock.load() == 2) std::this_thread::yield();
  if (g_ulock_waiters_lock.load() != 1) std::abort();
  ulock_waiters_unlock();
  exec.join();
  uint64_t current = ulock_waiter_enter(addr);
  ulock_waiter_enter(addr);
  if (ulock_waiter_leave(addr, old) != 2 || ulock_waiter_leave(addr, current) != 1 ||
      ulock_waiter_leave(addr, old) != 1 || ulock_waiter_leave(addr, current) != 0 ||
      ulock_waiter_leave(addr, old) != 0) std::abort();
  puts("unfair lock exec: held lock respected, stale waiter preserves wake and count");
  check_reset();
  assert(aio_resets == 2 && fork_resets == 1);
  puts("psynch and live threads: clean pages untouched, child reset, parent intact, psynch exec cleared");
}
