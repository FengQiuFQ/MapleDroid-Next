// SPDX-License-Identifier: GPL-3.0-or-later

// Exercise real shared extraction at mmap's return boundary. Only this test
// translation unit interposes mmap; production has no scheduling/test hook.
#define main existing_memobjtest_main
#include "memobjtest.cpp"
#undef main
#include "../../kernel/lock.h"

// Observe the extracting thread's real lock acquisitions only in this translation
// unit. The production futex Lock deliberately exposes no lock-state accessor.
namespace idroid::memobj {
namespace {
thread_local idroid::Lock* g_test_held_lock = nullptr;
struct Hold {
  idroid::Hold real;
  idroid::Lock* previous;
  explicit Hold(idroid::Lock& lock) : real(lock), previous(g_test_held_lock) {
    g_test_held_lock = &lock;
  }
  ~Hold() { g_test_held_lock = previous; }
};
}  // namespace
}  // namespace idroid::memobj

static void* shared_handoff_mmap(void*, size_t, int, int, int, off_t);
#define mmap shared_handoff_mmap
#ifndef MEMOBJ_SNAPSHOT_SOURCE
#define MEMOBJ_SNAPSHOT_SOURCE "../../kernel/memobj.cpp"
#endif
#include MEMOBJ_SNAPSHOT_SOURCE
#undef mmap

static constexpr uint64_t kSource = 0x402000000ull;
static constexpr uint64_t kDest = 0x402100000ull;
static constexpr uint64_t kView = 0x402200000ull;
static constexpr uint64_t kLength = 128 * 1024;
static bool g_intercept = false;
static bool g_intercepted = false;
static bool g_split = false;
static int g_replacement = 0;
static pthread_t g_observer;
static bool g_observer_pending = false;

static void check_shared(bool ok, const char* message) {
  char label[160];
  snprintf(label, sizeof label, "%s shared handoff %s", g_split ? "split" : "single", message);
  check(ok, label);
}

static void* observe_shared(void*) {
  {
    memobj::SnapshotBacking snap;
    check_shared(!memobj::find_local_snapshot(kSource, kLength, &snap), "rejects stale snapshot records");
  }
  if (mmap(reinterpret_cast<void*>(kDest), kLength, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
    fatal("map shared handoff copy target");
  const int copy_result = memobj::vm_copy(kSource, kLength, kDest);
  check_shared(copy_result == 0 && *reinterpret_cast<const uint8_t*>(kDest) == 0x69 &&
                   *reinterpret_cast<const uint8_t*>(kDest + kLength - 1) == 0x69,
               "vm_copy returns the current source bytes");
  vm::release(kDest, kLength);
  uint64_t size = kLength, entry_id = 0;
  uint32_t port = 0;
  const int entry_result = memobj::make_entry(&size, kSource, PROT_READ | 0x200000u, 0, &port);
  bool mapped = false;
  if (!entry_result && ipc::kobject_of(port, &entry_id) == mig::Kobj::kMemEntry) {
    uint64_t view = kView;
    mapped = !memobj::map_entry(entry_id, &view, kLength, 0, 0, 0, true, PROT_READ);
  }
  check_shared(mapped && *reinterpret_cast<const uint8_t*>(kView) == 0x69 &&
                   *reinterpret_cast<const uint8_t*>(kView + kLength - 1) == 0x69,
               "VM_COPY entry returns the current source bytes");
  if (mapped) vm::release(kView, kLength);
  if (port) ipc::port_deallocate(port);
  return nullptr;
}

static void* shared_handoff_mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off) {
  void* result = mmap(addr, len, prot, flags, fd, off);
  if (!g_intercept || result == MAP_FAILED || reinterpret_cast<uint64_t>(addr) != kSource ||
      len != kLength || (flags & (MAP_SHARED | MAP_FIXED)) != (MAP_SHARED | MAP_FIXED))
    return result;
  g_intercept = false;
  g_intercepted = true;
  // The original file is no longer mapped. Force collect/reuse before the
  // extraction caller can replace its LocalMaps, then use both public APIs.
  memobj::collect_unlocked();
  int replacement_fd = memobj::new_backing(kLength, &g_replacement, true);
  void* replacement = mmap(nullptr, kLength, PROT_READ | PROT_WRITE, MAP_SHARED, replacement_fd, 0);
  if (replacement_fd < 0 || replacement == MAP_FAILED) fatal("create shared handoff replacement");
  memset(replacement, 0xa7, kLength);
  munmap(replacement, kLength);
  close(replacement_fd);
  // No observer exists yet: this samples the extracting thread's guard, not
  // a lock the new peer might itself acquire just after pthread_create.
  const bool remap_guarded = memobj::g_test_held_lock == &memobj::g_local_lock;
  if (pthread_create(&g_observer, nullptr, observe_shared, nullptr))
    fatal("start shared handoff observer");
  // The old implementation leaves lookup unlocked here: finish the observer
  // before returning. A serialized replacement holds LocalGuard, so join only
  // after make_entry has published its records and released that guard.
  if (remap_guarded) g_observer_pending = true;
  else pthread_join(g_observer, nullptr);
  return result;
}

int main() {
  char root[] = "/tmp/memobj-shared.XXXXXX";
  if (!mkdtemp(root)) fatal("make shared handoff directory");
  snprintf(path::g_shm_dir, sizeof path::g_shm_dir, "%s/.ikernel-shm", root);
  shm::init();
  memobj::init();
  for (bool split : {false, true}) {
    g_split = split;
    if (mmap(reinterpret_cast<void*>(kSource), kLength, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
      fatal("map shared handoff source");
    memset(reinterpret_cast<void*>(kSource), 0x69, kLength);
    uint64_t size = kLength;
    uint32_t snapshot_port = 0;
    if (memobj::make_entry(&size, kSource, PROT_READ | 0x200000u, 0, &snapshot_port))
      fatal("snapshot shared handoff source");
    ipc::port_deallocate(snapshot_port);
    // Logically READ-only guards survive prepare_write, the review's exact case.
    memobj::on_protect(kSource, kLength, PROT_READ);
    if (split) memobj::on_protect(kSource + kLength / 2, kLength / 2, PROT_READ | PROT_EXEC);
    g_intercept = true;
    g_intercepted = false;
    g_replacement = 0;
    size = kLength;
    uint32_t shared_port = 0;
    const int shared_result = memobj::make_entry(&size, kSource, PROT_READ | 0x400000u, 0, &shared_port);
    g_intercept = false;
    if (g_observer_pending) {
      pthread_join(g_observer, nullptr);
      g_observer_pending = false;
    }
    check_shared(shared_result == 0 && g_intercepted, "exercises the real replacement boundary");
    check_shared(*reinterpret_cast<const uint8_t*>(kSource) == 0x69 &&
                     *reinterpret_cast<const uint8_t*>(kSource + kLength - 1) == 0x69,
                 "preserves the owner's source bytes");
    vm::release(kSource, kLength);
    if (shared_port) ipc::port_deallocate(shared_port);
    if (g_replacement) memobj::port_gone(g_replacement);
    memobj::collect_unlocked();
  }
  cleanup_dir(path::g_shm_dir);
  if (rmdir(root)) fatal("remove shared handoff directory");
  printf("memobjsharedsnapshottest: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
