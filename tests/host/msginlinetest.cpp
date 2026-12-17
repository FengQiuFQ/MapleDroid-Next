// SPDX-License-Identifier: GPL-3.0-or-later

// Reuse the public IPC test's surrounding-kernel stubs, not its message storage.
#define main existing_msgtest_main
#include "msgtest.cpp"
#undef main

#ifndef EXPECT_INLINE
#define EXPECT_INLINE 1
#endif

// GNU ld interposition counts real arena operations without product instrumentation.
static thread_local bool counting;
static thread_local unsigned allocations, frees;
static thread_local size_t message_bytes;
extern "C" void* __real__ZN6idroid3shm5allocEm(size_t);
extern "C" void* __real__ZN6idroid3shm9alloc_rawEm(size_t);
extern "C" void __real__ZN6idroid3shm4freeEPv(void*);
extern "C" void* __wrap__ZN6idroid3shm5allocEm(size_t size) {
  if (counting) { ++allocations; message_bytes = size; }
  return __real__ZN6idroid3shm5allocEm(size);
}
extern "C" void* __wrap__ZN6idroid3shm9alloc_rawEm(size_t size) {
  if (counting) ++allocations;
  return __real__ZN6idroid3shm9alloc_rawEm(size);
}
extern "C" void __wrap__ZN6idroid3shm4freeEPv(void* p) {
  if (counting && p) ++frees;
  __real__ZN6idroid3shm4freeEPv(p);
}

static uint64_t send_pattern(uint32_t port, uint32_t len, uint32_t disposition = 20) {
  uint8_t raw[24 + 4096] = {};
  uint32_t header[6] = {disposition, 24 + len, port, 0, 0, len};
  memcpy(raw, header, sizeof header);
  for (uint32_t i = 0; i < len; ++i) raw[24 + i] = static_cast<uint8_t>(i * 7 + len);
  return ipc::kernel_send(port, disposition, raw, 24 + len);
}

static bool receive_pattern(uint32_t port, uint32_t len) {
  uint8_t raw[24 + 4096 + 128] = {};
  uint32_t size = 0, id = 0;
  uint64_t result = ipc::receive_into(port, 2, reinterpret_cast<uint64_t>(raw), sizeof raw, &size);
  memcpy(&id, raw + 20, 4);
  if (result || size != 24 + len || id != len) return false;
  for (uint32_t i = 0; i < len; ++i)
    if (raw[24 + i] != static_cast<uint8_t>(i * 7 + len)) return false;
  return true;
}

int main() {
  shm::init();
  ipc::init(100);
  uint32_t port = ipc::port_allocate(1);
  check(port != 0, "allocate measured receiver");
  for (uint32_t len = 0; len <= 32; ++len) {
    allocations = frees = 0;
    message_bytes = 0;
    counting = true;
    bool ok = send_pattern(port, len) == 0 && receive_pattern(port, len);
    counting = false;
    unsigned expected = 1 + (len && (!EXPECT_INLINE || len > 24));
    printf("body=%u alloc=%u free=%u message=%zu expected=%u\n",
           len, allocations, frees, message_bytes, expected);
    check(ok && allocations == expected && frees == expected,
          "body ownership and exact arena operations");
  }
  for (uint32_t len : {64u, 4096u})
    check(!send_pattern(port, len) && receive_pattern(port, len), "external payload control");

  // Producer stack mutation and normal/too-small/discard receive lifetimes.
  for (uint32_t len : {0u, 1u, 23u, 24u, 25u, 28u})
    check(!send_pattern(port, len), "queue independent sender buffers");
  for (uint32_t len : {0u, 1u, 23u, 24u, 25u, 28u}) {
    uint8_t small[24] = {};
    uint32_t size = 0;
    if (len) {
      check(ipc::receive_into(port, 2 | 4, reinterpret_cast<uint64_t>(small), sizeof small, &size) ==
                ipc::MACH_RCV_TOO_LARGE, "retain a short receive with MACH_RCV_LARGE");
    }
    check(receive_pattern(port, len), "queued payload survives a short retained receive");
  }
  for (uint32_t len : {24u, 25u}) {
    uint8_t small[24] = {};
    uint32_t size = 0;
    check(!send_pattern(port, len) &&
              ipc::receive_into(port, 2, reinterpret_cast<uint64_t>(small), sizeof small, &size) ==
                  ipc::MACH_RCV_TOO_LARGE && !ipc::peek(port, &size),
          "discard frees either storage form");
  }

  // Shared bodies outlive the producing process and its former stack.
  const int parent = ipc::current_task();
  check(!ipc::special_port_set(parent, 4, port), "publish child bootstrap receiver");
  const int child_task = ipc::task_create_for_spawn(101, parent);
  check(child_task >= 0, "create producer task");
  if (child_task < 0) return 1;
  pid_t child = fork();
  check(child >= 0, "fork producer");
  if (child < 0) return 1;
  if (!child) {
    shm::reset_after_fork();
    ipc::become_task(child_task);
    uint32_t inherited = 0;
    if (ipc::special_port_get(child_task, 4, &inherited)) _exit(1);
    for (uint32_t len : {0u, 1u, 24u, 25u, 4096u})
      if (send_pattern(inherited, len, 19)) _exit(2);
    _exit(0);
  }
  int status = 0;
  check(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
        "producer exited after enqueue");
  ipc::task_destroy(child_task, 101);
  for (uint32_t len : {0u, 1u, 24u, 25u, 4096u})
    check(receive_pattern(port, len), "payload survives producing task teardown");
  check(!ipc::special_port_set(parent, 4, 0), "release bootstrap reference");
  check(!ipc::port_destruct(port, 0, 0), "release measured receiver");
  if (failures) return 1;
  puts("msginlinetest: all ok");
}
