// SPDX-License-Identifier: GPL-3.0-or-later

// Real memfd/folio reproduction. Include the selected production source so
// zero() can also be checked with a larger arithmetic granule on a 4 KiB host.
// This does not emulate a different host kernel page size.
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#ifndef SHM_ZERO_SOURCE
#define SHM_ZERO_SOURCE "../../kernel/shm.cpp"
#endif
#include SHM_ZERO_SOURCE

#ifndef REQUIRE_RELEASE
#define REQUIRE_RELEASE 1
#endif
#ifndef MADV_COLLAPSE
#define MADV_COLLAPSE 25
#endif

namespace {
size_t host_page;
void* interior;
size_t interior_len;
int current_fd;
bool refuse_remove;
bool observe_remove;
size_t before_remove, after_remove;
blkcnt_t blocks_before, blocks_after;
int remove_error;

size_t resident(void* p, size_t len) {
  unsigned char bits[64]{};
  if (len / host_page > sizeof bits || mincore(p, len, bits)) std::abort();
  size_t n = 0;
  for (size_t i = 0; i < len / host_page; ++i) n += bits[i] & 1;
  return n;
}

blkcnt_t blocks() {
  struct stat st{};
  if (fstat(current_fd, &st)) std::abort();
  return st.st_blocks;
}

struct Stats {
  unsigned cases{}, collapsed{}, collapse_failed{}, remove_failed{};
  unsigned remained{}, rebuilt{};
  size_t resident_before{}, resident_after{}, resident_final{};
  blkcnt_t released_blocks{}, rebuilt_blocks{};
};
}  // namespace

extern "C" int __real_madvise(void*, size_t, int);
extern "C" int __wrap_madvise(void* p, size_t len, int advice) {
  if (advice != MADV_REMOVE) return __real_madvise(p, len, advice);
  if (p != interior || len != interior_len) std::abort();
  if (observe_remove) {
    before_remove = resident(p, len);
    blocks_before = blocks();
  }
  const int rc = refuse_remove ? (errno = EOPNOTSUPP, -1) : __real_madvise(p, len, advice);
  const int saved = errno;
  remove_error = rc ? saved : 0;
  if (observe_remove) {
    after_remove = resident(p, len);
    blocks_after = blocks();
  }
  errno = saved;
  return rc;
}

int main() {
  host_page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  constexpr size_t span = 2u << 20;
  int failures = 0;
  for (size_t granule : {size_t{4096}, size_t{16384}, size_t{65536}}) {
    if (granule < host_page) continue;
    for (int mode = 0; mode < 4; ++mode) {
      for (int observe = 0; observe < 2; ++observe) {
      observe_remove = observe;
      Stats stats;
      for (unsigned iteration = 0; iteration < 64; ++iteration) {
        current_fd = static_cast<int>(syscall(SYS_memfd_create, "shm-zero-test", 1));
        if (current_fd < 0 || ftruncate(current_fd, span)) std::abort();
        void* reservation = mmap(nullptr, 2 * span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (reservation == MAP_FAILED) std::abort();
        auto* bytes = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(reservation) + span - 1) & ~(span - 1));
        if (mmap(bytes, span, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, current_fd, 0) != bytes)
          std::abort();
        if (mode == 1 && __real_madvise(bytes, span, MADV_NOHUGEPAGE)) std::abort();
        // Match shmtest's aligned page + half-page, then exercise both edges.
        const size_t offset = granule + (iteration & 1 ? 17 : 0);
        const size_t length = (iteration & 1 ? 2 : 1) * granule + granule / 2;
        auto* start = bytes + offset;
        if (mode >= 2 && __real_madvise(bytes, span, MADV_HUGEPAGE)) std::abort();
        if (mode == 2) memset(bytes, 0x5a, span);
        else memset(start - 1, 0x5a, length + 2);
        if (mode == 2) {
          if (__real_madvise(bytes, span, MADV_COLLAPSE)) ++stats.collapse_failed;
          else ++stats.collapsed;
        }
        const uintptr_t mask = granule - 1;
        interior = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(start) + mask) & ~mask);
        const uintptr_t end = reinterpret_cast<uintptr_t>(start) + length;
        interior_len = (end & ~mask) - reinterpret_cast<uintptr_t>(interior);
        idroid::shm::g_page = granule;
        refuse_remove = iteration == 63;
        idroid::shm::zero(start, length);
        const size_t final = resident(interior, interior_len);
        const blkcnt_t final_blocks = observe ? blocks() : 0;
        ++stats.cases;
        if (observe) {
          stats.resident_before += before_remove;
          stats.resident_after += after_remove;
        }
        stats.resident_final += final;
        stats.remove_failed += remove_error != 0;
        if (!remove_error) {
          stats.remained += final != 0;
          if (observe) {
            stats.rebuilt += after_remove == 0 && final != 0;
            stats.released_blocks += blocks_before - blocks_after;
            stats.rebuilt_blocks += final_blocks - blocks_after;
          }
          // Only the per-mapping base-page fixture excludes a concurrent
          // kernel collapse. The other modes measure it, not promise absence.
          if (REQUIRE_RELEASE && mode == 1 && final != 0) ++failures;
        } else if (!refuse_remove) {
          ++failures;
        }
        // Only now read the data. Verify the whole outside range, not just sentinels.
        bool correct = true;
        for (size_t i = 0; i < span; ++i) {
          const uint8_t want = i >= offset && i < offset + length ? 0
              : mode == 2 || i == offset - 1 || i == offset + length ? 0x5a : 0;
          if (bytes[i] != want) { correct = false; break; }
        }
        if (!correct) ++failures;
        if (munmap(reservation, 2 * span) || close(current_fd)) std::abort();
      }
      printf("granule=%zu host=%zu mode=%d observed=%d cases=%u collapse=%u collapse_failed=%u "
             "remove_failed=%u remained=%u rebuilt=%u resident_before=%zu "
             "resident_after=%zu resident_final=%zu released_blocks=%lld rebuilt_blocks=%lld\n",
             granule, host_page, mode, observe, stats.cases, stats.collapsed, stats.collapse_failed,
             stats.remove_failed, stats.remained, stats.rebuilt, stats.resident_before,
             stats.resident_after, stats.resident_final, static_cast<long long>(stats.released_blocks),
             static_cast<long long>(stats.rebuilt_blocks));
      }
    }
  }
  // A kernel collapse can repopulate a correctly punched hole without any
  // userspace read of it. Make that ordering explicit instead of depending
  // on whether khugepaged happens to run between zero() and mincore().
  for (int policy = 0; policy < 2; ++policy) {
    current_fd = static_cast<int>(syscall(SYS_memfd_create, "shm-collapse-control", 1));
    if (current_fd < 0 || ftruncate(current_fd, span)) std::abort();
    void* reservation = mmap(nullptr, 2 * span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (reservation == MAP_FAILED) std::abort();
    auto* bytes = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(reservation) + span - 1) & ~(span - 1));
    if (mmap(bytes, span, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, current_fd, 0) != bytes)
      std::abort();
    if (__real_madvise(bytes, span, policy ? MADV_NOHUGEPAGE : MADV_HUGEPAGE)) std::abort();
    memset(bytes, 0x5a, span);
    interior = bytes + host_page;
    interior_len = host_page;
    idroid::shm::g_page = host_page;
    refuse_remove = false;
    observe_remove = true;
    idroid::shm::zero(interior, host_page + host_page / 2);
    const size_t punched = resident(interior, host_page);
    const blkcnt_t punched_blocks = blocks();
    const int rc = __real_madvise(bytes, span, MADV_COLLAPSE);
    const int error = rc ? errno : 0;
    const size_t collapsed = resident(interior, host_page);
    const blkcnt_t collapsed_blocks = blocks();
    printf("collapse_control nohuge=%d remove_error=%d punched=%zu collapse_rc=%d "
           "collapse_errno=%d final=%zu block_delta=%lld\n", policy, remove_error,
           punched, rc, error, collapsed, static_cast<long long>(collapsed_blocks - punched_blocks));
    if (remove_error || (policy && punched) || (!rc && !collapsed) || (policy && !rc)) ++failures;
    // No content read before the two residency observations.
    for (size_t i = 0; i < span; ++i) {
      const uint8_t want = i >= host_page && i < 2 * host_page + host_page / 2 ? 0 : 0x5a;
      if (bytes[i] != want) { ++failures; break; }
    }
    if (munmap(reservation, 2 * span) || close(current_fd)) std::abort();
  }
  printf("shmzerotest: failures=%d require_release=%d\n", failures, REQUIRE_RELEASE);
  return failures ? 1 : 0;
}
