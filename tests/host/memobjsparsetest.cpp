// SPDX-License-Identifier: GPL-3.0-or-later

// Reuse only the host stubs. Both snapshots run the real public memobj APIs.
#define main existing_memobjtest_main
#include "memobjtest.cpp"
#undef main
#ifndef MEMOBJ_SPARSE_SOURCE
#define MEMOBJ_SPARSE_SOURCE "../../kernel/memobj.cpp"
#endif
#include MEMOBJ_SPARSE_SOURCE

int main() {
  char root[] = "/tmp/memobj-sparse.XXXXXX";
  if (!mkdtemp(root)) fatal("make sparse snapshot directory");
  snprintf(path::g_shm_dir, sizeof path::g_shm_dir, "%s/shm", root);
  shm::init();
  memobj::init();
  struct sigaction sa {};
  sa.sa_sigaction = segv_handler;
  sa.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &sa, nullptr);
  const uint64_t hpage = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
  constexpr uint64_t src = 0x402000000ull, dst = 0x404000000ull, len = 8 << 20;
  for (bool entry : {true, false}) {
    if (mmap(reinterpret_cast<void*>(src), len, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
      fatal("map sparse snapshot source");
    // Bound this fixture's initial population independently of the runner's THP policy.
    if (madvise(reinterpret_cast<void*>(src), len, MADV_NOHUGEPAGE))
      fatal("disable huge pages on the fixture source");
    const uint64_t offsets[] = {0, 511 * hpage, len - hpage};
    for (uint64_t off : offsets) *reinterpret_cast<uint8_t*>(src + off) = 0x69;

    uint64_t id = 0, size = len, mapped = dst;
    uint32_t port = 0;
    if (entry) {
      if (memobj::make_entry(&size, src, PROT_READ | PROT_WRITE | 0x200000u, 0, &port) ||
          ipc::kobject_of(port, &id) != mig::Kobj::kMemEntry ||
          memobj::map_entry(id, &mapped, len, 0, 0, 0, true,
                            PROT_READ | PROT_WRITE))
        fatal("make sparse VM_COPY snapshot");
    } else {
      if (mmap(reinterpret_cast<void*>(dst), len, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED ||
          memobj::vm_copy(src, len, dst)) fatal("make sparse vm_copy snapshot");
      memobj::SnapshotBacking snapshot;
      if (!memobj::find_local_snapshot(dst, len, &snapshot)) fatal("find sparse snapshot");
      id = static_cast<uint64_t>(snapshot.entry_id);
    }

    // Observe physical backing allocation BEFORE reading any snapshot holes.
    int fd = memobj::fd_for(static_cast<int>(id), true);
    struct stat st {};
    if (fd < 0 || fsync(fd) || fstat(fd, &st)) fatal("stat sparse snapshot backing");
    close(fd);
    const uint64_t allocated = static_cast<uint64_t>(st.st_blocks) * 512;
    printf("sparse %s bytes=%llu allocated=%llu populated=%llu\n",
           entry ? "VM_COPY" : "vm_copy", (unsigned long long)len,
           (unsigned long long)allocated, (unsigned long long)(3 * hpage));
    check(allocated < len / 4, entry ? "VM_COPY keeps untouched anonymous holes sparse"
                                    : "vm_copy keeps untouched anonymous holes sparse");
    bool exact = true;
    for (uint64_t off = 0; off < len; ++off) {
      const uint8_t want = (off == offsets[0] || off == offsets[1] || off == offsets[2]) ? 0x69 : 0;
      if (*reinterpret_cast<const uint8_t*>(dst + off) != want) exact = false;
    }
    check(exact, entry ? "VM_COPY preserves all populated and zero bytes"
                      : "vm_copy preserves all populated and zero bytes");
    *reinterpret_cast<volatile uint8_t*>(src + hpage) = 0xa7;
    *reinterpret_cast<volatile uint8_t*>(dst) = 0x3c;
    check(*reinterpret_cast<const uint8_t*>(dst + hpage) == 0 &&
              *reinterpret_cast<const uint8_t*>(src) == 0x69,
          entry ? "VM_COPY retains bidirectional CoW isolation"
                : "vm_copy retains bidirectional CoW isolation");
    vm::release(src, len);
    vm::release(dst, len);
    if (port) ipc::port_deallocate(port);
    memobj::collect_unlocked();
  }
  cleanup_dir(path::g_shm_dir);
  if (rmdir(root)) fatal("remove sparse snapshot directory");
  printf("memobjsparsetest: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
