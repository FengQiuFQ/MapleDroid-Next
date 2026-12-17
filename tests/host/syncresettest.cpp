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

// Count actual header reads, and allow just the initial probe to be short.
namespace idroid::loader {
static int header_reads;
static size_t probe_limit;
static ssize_t pread(int fd, void* dst, size_t size, off_t offset) {
  if (++header_reads == 1 && probe_limit && size > probe_limit) size = probe_limit;
  return ::pread(fd, dst, size, offset);
}
}  // namespace idroid::loader

#include "../../kernel/loader.cpp"
#include "../../kernel/signals.cpp"

static bool test_mac;
bool idroid::identity::mac() { return test_mac; }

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
static std::atomic<bool> block_log{false}, in_log{false}, finish_log{false};
void idroid::logf(const char*, ...) {
  if (!block_log) return;
  in_log = true;
  while (!finish_log) std::this_thread::yield();
}

static void check_macho_header() {
  using namespace idroid::loader;
  using namespace idroid::macho;
  int fd = static_cast<int>(syscall(SYS_memfd_create, "header", 1));
  if (fd < 0) std::abort();
  uint8_t hdr[kHeaderSize];
  uint64_t base, limit;
  auto read_header = [&](size_t size, size_t probe = 0) {
    header_reads = 0;
    probe_limit = probe;
    base = 0;
    limit = size;
    return read_macho_header(fd, "fixture", base, limit, hdr);
  };
  uint32_t thin[8] = {kMagic64, kCpuTypeArm64, 2, 2, 0, 0, 0, 0};
  for (uint32_t type : {2u, 7u}) {
    thin[3] = type;
    if (pwrite(fd, thin, sizeof thin, 0) != sizeof thin) std::abort();
    assert(read_header(sizeof thin) && header_reads == 1 && !memcmp(hdr, thin, sizeof thin));
    assert(base == 0 && limit == sizeof thin);
  }
  assert(read_header(sizeof thin, 8) && header_reads == 2 && parse_header(hdr).filetype == 7);
  assert(!read_header(sizeof thin - 1));
  if (ftruncate(fd, sizeof thin - 1)) std::abort();
  assert(!read_header(sizeof thin));  // shrank since fstat

  for (bool wide : {false, true}) {
    uint32_t fat[18] = {};
    fat[0] = __builtin_bswap32(wide ? 0xcafebabf : 0xcafebabe);
    fat[1] = __builtin_bswap32(2);
    for (int i : {0, 1}) {
      uint32_t* a = fat + 2 + i * (wide ? 8 : 5);
      a[0] = __builtin_bswap32(kCpuTypeArm64);
      a[1] = __builtin_bswap32(i * 2);
      a[wide ? 3 : 2] = __builtin_bswap32(128 + i * 64);
      a[wide ? 5 : 3] = __builtin_bswap32(sizeof thin);
      thin[2] = i * 2;
      if (pwrite(fd, thin, sizeof thin, 128 + i * 64) != sizeof thin) std::abort();
    }
    if (pwrite(fd, fat, sizeof fat, 0) != sizeof fat) std::abort();
    test_mac = false;
    assert(read_header(224) && base == 128 && limit == 32 && parse_header(hdr).cpusubtype == 0);
    test_mac = true;
    assert(read_header(224) && base == 192 && limit == 32 && parse_header(hdr).cpusubtype == 2);
    assert(read_header(224, 8) && base == 192 && limit == 32 && parse_header(hdr).cpusubtype == 2);
    assert(read_header(223) && base == 128 && parse_header(hdr).cpusubtype == 0);
    assert(!read_header(159));
    fat[2 + (wide ? 5 : 3)] = __builtin_bswap32(31);
    if (pwrite(fd, fat, sizeof fat, 0) != sizeof fat) std::abort();
    assert(!read_header(159));  // first slice fits, but not its header
  }
  test_mac = false;
  close(fd);
  printf("Mach-O headers: 1 pread each for executable and dyld, short reads and fat32/64 selection ok\n");
}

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

static void check_call_snapshot() {
  using namespace idroid;
  ThreadHost peer{};
  peer.thread_port = 44;
  live_add(&peer);
  auto& frame = peer.fast_uc;
  auto& m = frame.uc_mcontext;
  m.regs[0] = 12;
  m.regs[1] = 34;
  peer.fast_q[0] = 56;
  call_enter(&peer, &frame);
  assert(!thread_suspend_port(44) && load(&peer.call_state) == 2);
  uint32_t regs[132] = {}, count = 132;
  assert(!thread_get_state_port(44, 6, regs, &count));
  assert(count == 68 && regs[0] == 12 && regs[2] == 34 && peer.suspend_count == 1);
  count = 132;
  assert(!thread_get_state_port(44, 17, regs, &count) && count == 132 && regs[0] == 56);

  // A rejected query's synchronous diagnostic must not hold thread control.
  block_log = true;
  std::thread invalid([&] {
    uint32_t invalid_count = 131, invalid_regs[132] = {};
    assert(thread_get_state_port(44, 17, invalid_regs, &invalid_count) == 4 && invalid_count == 131);
  });
  while (!in_log) std::this_thread::yield();
  std::atomic<bool> resumed{false};
  std::thread resumer([&] {
    assert(!thread_resume_port(44));
    resumed = true;
  });
  for (int i = 0; i < 1000 && !resumed; ++i) usleep(1000);
  const bool resumed_before_log = resumed;
  finish_log = true;
  invalid.join();
  resumer.join();
  block_log = false;
  assert(resumed_before_log && !thread_suspend_port(44));
  puts("thread snapshot: rejected query logging does not hold suspend/resume lock");

  // Stop the writer after closing publication, while a reader still owns
  // the entry frame, then pause it between the two result stores.
  std::atomic<bool> returning{false}, writeback{false}, partial{false}, finish{false}, replaced{false}, leave{false};
  std::thread writer([&] {
    // A return logger can still block before the first register write.
    returning = true;
    while (!writeback) std::this_thread::yield();
    begin_call_writeback(&peer);
    m.regs[0] = 78;
    partial = true;
    while (!finish) std::this_thread::yield();
    m.regs[1] = 90;
    m.pstate = 0x20000000;
    publish_call_snapshot(&peer);
    replaced = true;
    while (!leave) std::this_thread::yield();
    begin_call_writeback(&peer);
    stop_if_suspended(&peer, &frame);
  });
  while (!returning) std::this_thread::yield();
  count = 132;
  assert(!thread_get_state_port(44, 6, regs, &count));
  assert(count == 68 && regs[0] == 12 && regs[2] == 34 && peer.suspend_count == 1);
  count = 132;
  assert(!thread_get_state_port(44, 17, regs, &count) && count == 132 && regs[0] == 56);
  {
    RetiredHold reader;
    writeback = true;
    while (load(&peer.call_state)) std::this_thread::yield();
    assert(!partial && m.regs[0] == 12 && m.regs[1] == 34);
  }
  while (!partial) std::this_thread::yield();
  uint32_t saved[132];
  memcpy(saved, regs, sizeof saved);
  assert(thread_get_state_port(44, 6, regs, &count) == 5);
  assert(count == 132 && !memcmp(saved, regs, sizeof saved) && peer.suspend_count == 1);
  finish = true;
  while (!replaced) std::this_thread::yield();
  assert(!load(&peer.stopped));
  assert(!thread_get_state_port(44, 6, regs, &count));
  assert(count == 68 && regs[0] == 78 && regs[2] == 90 && regs[66] == 0x20000000);
  leave = true;
  while (!load(&peer.stopped)) std::this_thread::yield();
  count = 132;
  assert(!thread_get_state_port(44, 1, regs, &count));
  assert(count == 70 && regs[0] == 6 && regs[1] == 68 && regs[2] == 78 &&
         regs[4] == 90 && regs[68] == 0x20000000 && peer.suspend_count == 1);
  assert(!thread_resume_port(44));
  writer.join();
  live_remove(&peer);
  puts("thread snapshot: blocked and returning GPR/NEON, writeback exclusion, timeout and parked result ok");
}

int main() {
  using namespace idroid::loader;
  check_cache_writes();
  check_macho_header();
  check_dyld_scan();
  check_call_snapshot();
  auto register_paths = [] {
    for (uint64_t i = 0; i < 16; ++i) register_file(1, i, "/inherited/path");
  };
  register_paths();
  idroid::ThreadHost self{}, peer{};
  // No published port can wake a new suspended thread outside the full table.
  for (auto& slot : idroid::g_live) slot.store(&self);
  idroid::live_add(&peer);
  assert(!idroid::thread_hold_start(&peer) && !peer.suspend_count);
  idroid::g_live[idroid::kMaxLive - 1] = nullptr;
  idroid::live_add(&peer);
  assert(idroid::thread_hold_start(&peer));
  peer.thread_port = 42;
  // Pause resume before lookup, and reuse the same block for a different port.
  idroid::g_retired_lock = 2;
  std::atomic<int> stale{-1};
  std::thread resume([&] { stale = idroid::thread_resume_port(42); });
  while (idroid::g_retired_lock.load() == 2 && stale.load() == -1) std::this_thread::yield();
  assert(stale.load() == -1);
  peer.thread_port = 43;
  idroid::g_retired_lock = 0;
  resume.join();
  assert(stale == 4 && peer.suspend_count == 1);
  assert(!idroid::thread_resume_port(43) && idroid::thread_wait_start(&peer));
  idroid::live_remove(&peer);
  assert(!idroid::thread_hold_start(&peer));
  for (auto& slot : idroid::g_live) slot.store(nullptr);
  puts("suspended start registration: full table, last slot and retirement ok");
  idroid::g_tls_th = &self;
  idroid::g_live[1] = &self;
  self.host_tid = gettid();
  for (bool setexec : {false, true}) {
    idroid::live_add(&peer);
    assert(idroid::thread_hold_start(&peer));
    assert(!idroid::thread_suspend_port(43));
    bool entered = true;
    std::thread start([&] { entered = idroid::thread_wait_start(&peer); });
    while (!idroid::load(&peer.stopped)) std::this_thread::yield();
    uint32_t regs[68], count = 68;
    assert(idroid::thread_get_state_port(43, 6, regs, &count) == 5);
    if (setexec) idroid::drop_starts_on_exec(false);
    else idroid::threads_retired_reset();
    start.join();
    assert(!entered && !peer.suspend_count && !idroid::live_has(&peer));
    assert(idroid::g_live[1] == &self);
  }
  puts("suspended start: stale resume, pre-entry registers and exec cancellation ok");
  self.host_tid = 0;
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
