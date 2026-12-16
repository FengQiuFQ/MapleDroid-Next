// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of Mach message passing (kernel/ipc.cpp): a round trip of a complex message
// carrying one out-of-line memory descriptor. The received descriptor's deallocate bit
// says whether the receiver owns the memory, as XNU's ipc_kmsg_deflate_memory_descriptor
// sets it: deallocate is true for a virtual copy and false for a physical one
// (mach_msg_destroy frees the memory only when it is true).
//   scripts/test-host.sh
#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../kernel/commpage.h"
#include "../../kernel/ipc.h"
#include "../../kernel/memobj.h"
#include "../../kernel/mig.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"
#include "../../kernel/vm.h"

namespace idroid {
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
  abort();
}

// What kernel/ipc.cpp uses from the rest of ikernel; this test links it with shm.cpp only.
int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
  return pthread_create(t, attr, fn, arg);
}
static std::atomic<uint64_t> g_test_abs_time{0};
namespace commpage {
uint64_t absolute_time() { return g_test_abs_time.load(std::memory_order_acquire); }
}
namespace memobj {
void note_region(uint64_t, uint64_t) {}
}  // namespace memobj
namespace vm {
int map_anon(uint64_t* addr, uint64_t size, uint64_t, uint32_t, int) {
  void* p = calloc(1, size ? size : 1);
  if (!p) return 12;  // ENOMEM
  *addr = reinterpret_cast<uint64_t>(p);
  return 0;
}
int deallocate(uint64_t addr, uint64_t size) {
  (void)size;
  free(reinterpret_cast<void*>(addr));
  return 0;
}
}  // namespace vm
namespace proc {
Cred g_cred{};
Cred& cred() { return g_cred; }
int32_t asid() { return g_cred.euid ? 100011 : 100000; }
}  // namespace proc
namespace trap {
std::atomic<unsigned> queries{0};
int32_t audit_auid_of(int32_t asid) {
  ++queries;
  return asid == 100011 ? 71 : -1;
}
}  // namespace trap
namespace gpu {
void event_port_gone(uint64_t) {}
}
namespace memobj {
void port_gone(uint64_t) {}
void task_gone(int) {}
}
namespace fileport {
void collect() {}
void port_gone(uint64_t) {}
}
namespace iosurface {
static int released[17];
void port_gone(uint32_t id) {
  if (id < 17) ++released[id];
}
}
namespace mig {
bool parse(Request&) { return false; }
uint64_t serve(trap::Ctx&, Kobj, const Request&, uint8_t*, uint32_t, uint32_t* out_size,
               uint64_t* reply_notifier) {
  *out_size = 0;
  *reply_notifier = 0;
  return 0;
}
}  // namespace mig
}  // namespace idroid

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

struct Received {
  uint32_t size, copy, type, deallocate;
  uint64_t address;
};

// Sends one complex message with an OOL memory descriptor (copy option `copy`, the
// sender keeps the memory) to `port`, receives it, and reports the descriptor as the
// receiver sees it.
static Received roundtrip(uint32_t port, uint32_t copy, uint32_t payload_size) {
  static uint8_t payload[256];
  for (uint32_t i = 0; i < payload_size; ++i) payload[i] = static_cast<uint8_t>(i * 7 + 1);

  uint8_t msg[24 + 4 + 16 + 8] = {};
  uint32_t bits = 0x80000000u | 20;  // MACH_MSGH_BITS_COMPLEX, remote MAKE_SEND
  uint32_t size = sizeof msg, remote = port, local = 0, id = 0x4242, ndesc = 1;
  uint64_t address = reinterpret_cast<uint64_t>(payload);
  memcpy(msg, &bits, 4);
  memcpy(msg + 4, &size, 4);
  memcpy(msg + 8, &remote, 4);
  memcpy(msg + 12, &local, 4);
  memcpy(msg + 20, &id, 4);
  memcpy(msg + 24, &ndesc, 4);
  memcpy(msg + 28, &address, 8);
  msg[28 + 8] = 0;  // deallocate: the sender keeps its memory
  msg[28 + 9] = static_cast<uint8_t>(copy);
  msg[28 + 11] = 1;  // MACH_MSG_OOL_DESCRIPTOR
  memcpy(msg + 28 + 12, &payload_size, 4);

  trap::Ctx ctx{};
  ipc::MsgArgs a{};
  a.options = 1;  // MACH_SEND_MSG
  a.bits = bits;
  a.send_size = size;
  a.remote = port;
  a.id = id;
  a.buf = reinterpret_cast<uint64_t>(msg);
  uint64_t r = ipc::mach_msg(ctx, a);
  check(r == ipc::MACH_MSG_SUCCESS, "send");

  uint8_t rcv[512 + 68] = {};
  // A short receive includes the requested audit trailer in the required
  // capacity. Retry the same complex message with just the basic trailer.
  constexpr uint64_t large_audit = 2 | 4 | (3ull << 24);  // RCV_MSG | RCV_LARGE | TRAILER_AUDIT
  uint32_t required = 0;
  r = ipc::receive_into(port, large_audit, reinterpret_cast<uint64_t>(rcv), size + 52 - 1, &required);
  check(r == ipc::MACH_RCV_TOO_LARGE && required == size + 52, "complex receive needs audit trailer");

  ipc::MsgArgs b{};
  b.options = 2 | 0x100;  // MACH_RCV_MSG | MACH_RCV_TIMEOUT (no wait if the retry was lost)
  b.buf = reinterpret_cast<uint64_t>(rcv);
  b.rcv_size = size + 8;
  b.rcv_name = port;
  r = ipc::mach_msg(ctx, b);
  check(r == ipc::MACH_MSG_SUCCESS, "receive");
  if (r) return {};

  Received got{};
  uint32_t rbits, rsize, rndesc;
  memcpy(&rbits, rcv, 4);
  memcpy(&rsize, rcv + 4, 4);
  memcpy(&rndesc, rcv + 24, 4);
  check((rbits & 0x80000000u) != 0, "received complex");
  check(rsize == size, "received size");
  check(rndesc == 1, "received descriptor count");
  memcpy(&got.address, rcv + 28, 8);
  got.deallocate = rcv[28 + 8];
  got.copy = rcv[28 + 9];
  got.type = rcv[28 + 11];
  memcpy(&got.size, rcv + 28 + 12, 4);
  check(got.type == 1 && got.copy == copy && got.size == payload_size, "received descriptor");
  if (got.address) {
    check(memcmp(reinterpret_cast<void*>(got.address), payload, payload_size) == 0, "received memory");
    vm::deallocate(got.address, got.size);
  }
  uint32_t trailer_size;
  memcpy(&trailer_size, rcv + rsize + 4, 4);
  check(trailer_size == 8, "received trailer");
  return got;
}

// Semaphore waiters woken in another thread, and the semaphore's end right after. Each round
// starts `n` threads waiting on a new semaphore, runs `then` once all of them are asleep in the
// wait, and counts what the waits returned.
struct SemWaits {
  uint32_t sem;
  std::atomic<int> success, terminated, other;
};

static void* sem_waiter(void* arg) {
  SemWaits& w = *static_cast<SemWaits*>(arg);
  uint64_t r = ipc::semaphore_wait(w.sem, 3000000000ll);
  (r == 0 ? w.success : r == 37 ? w.terminated : w.other)++;
  return nullptr;
}

static bool sem_round(int n, void (*then)(uint32_t sem), int success, int terminated) {
  SemWaits w{ipc::semaphore_create(0), {0}, {0}, {0}};
  pthread_t t[4];
  for (int i = 0; i < n; ++i)
    if (pthread_create(&t[i], nullptr, sem_waiter, &w) != 0) fatal("msgtest: no thread");
  while (ipc::semaphore_waiters(w.sem) < n) usleep(50);
  then(w.sem);
  for (int i = 0; i < n; ++i) pthread_join(t[i], nullptr);
  return w.success == success && w.terminated == terminated && w.other == 0;
}

static void check_sem_rounds(int n, void (*then)(uint32_t sem), int success, int terminated, const char* what) {
  int bad = 0;
  for (int i = 0; i < 100; ++i) bad += !sem_round(n, then, success, terminated);
  if (bad) fprintf(stderr, "%d of 100 rounds differ: ", bad);
  check(bad == 0, what);
}

// Synthetic messages only. The first case is exactly the HID wake header.
static void sender_test(uint32_t port) {
  const auto saved = proc::g_cred;
  proc::g_cred = {41, 42, 0, 51, 52, 0};
  const int32_t kernel_token[8] = {-1, 0, 0, 0, 0, 0, 100000, 1};
  const int32_t task_token[8] = {71, 42, 52, 41, 51, getpid(), 100011, 1};
  for (int n = 0; n < 4; ++n) {
    const bool task = n & 1;
    const uint32_t size = n < 2 ? 24 : 32;
    uint32_t msg[] = {20, size, port, 0, 0, n < 2 ? 0u : 5u, 123, 456};
    const auto prior = trap::queries.load();
    uint64_t result;
    if (task) {
      trap::Ctx ctx{};
      ipc::MsgArgs a{};
      a.options = 1;
      a.bits = msg[0];
      a.send_size = size;
      a.remote = port;
      a.id = msg[5];
      a.buf = reinterpret_cast<uint64_t>(msg);
      result = ipc::mach_msg(ctx, a);
    } else {
      result = ipc::kernel_send(port, 20, reinterpret_cast<const uint8_t*>(msg), size);
    }
    check(!result, "sender: send");
    check(trap::queries.load() - prior == (task ? 1u : 0u), task ? "task queries session" : "no kernel lookup");
    uint32_t out[32] = {}, got = 0;
    result = ipc::receive_into(port, 3ull << 24, reinterpret_cast<uint64_t>(out), sizeof out, &got);
    check(!result && got == size && out[1] == size && out[3] == port && out[5] == msg[5] &&
          !memcmp(out + 6, msg + 6, size - 24), "sender: header and body");
    check(out[size / 4 + 1] == 52 &&
          !memcmp(out + size / 4 + 5, task ? task_token : kernel_token, sizeof kernel_token),
          task ? "task audit trailer" : "kernel audit trailer");
  }
  proc::g_cred = saved;
}

// A broker watches a service until a worker takes over its receive right.
// The first request can already be queued when the worker checks in.
static void service_handoff() {
  const int broker = ipc::current_task();
  const int worker = ipc::task_create_for_spawn(205, broker);
  if (worker < 0) fatal("msgtest: no worker");
  ipc::become_task(worker);
  uint32_t inbox = ipc::port_allocate(1);
  check(inbox && !ipc::special_port_set(worker, 4, inbox), "handoff: publish worker inbox");
  ipc::become_task(broker);
  uint32_t dest = 0;
  check(!ipc::special_port_get(worker, 4, &dest) && dest, "handoff: worker send right");
  uint32_t service = ipc::port_allocate(1);
  uint32_t a = ipc::port_allocate(3), b = ipc::port_allocate(3);
  check(!ipc::port_insert_member(service, a) && !ipc::port_insert_member(service, b),
        "handoff: broker watches both sets");
  uint32_t request[] = {20, 24, service, 0, 0, 43};
  check(!ipc::kernel_send(service, 20, reinterpret_cast<const uint8_t*>(request), sizeof request) &&
            ipc::peek(a, nullptr) && ipc::peek(b, nullptr), "handoff: first request pending");

  // COPY_SEND to the inbox, one MOVE_RECEIVE port descriptor.
  uint32_t msg[] = {0x80000013, 40, dest, 0, 0, 44, 1, service, 0, 16u << 16};
  trap::Ctx ctx{};
  ipc::MsgArgs send{};
  send.options = 1;
  send.bits = msg[0];
  send.send_size = sizeof msg;
  send.remote = dest;
  send.id = msg[5];
  send.buf = reinterpret_cast<uint64_t>(msg);
  check(!ipc::mach_msg(ctx, send), "handoff: move receive right");
  check(!ipc::peek(a, nullptr) && !ipc::peek(b, nullptr), "handoff: both broker sets are idle");

  ipc::become_task(worker);
  uint32_t out[16] = {}, size = 0;
  auto receive = [&](uint32_t name) {
    return ipc::receive_into(name, 2, reinterpret_cast<uint64_t>(out), sizeof out, &size);
  };
  check(!receive(inbox) && size == sizeof msg && ipc::port_is_receive(out[7]), "handoff: worker checks in");
  uint32_t local = out[7], status[10] = {}, count = 10;
  check(!ipc::port_get_attributes(local, 2, reinterpret_cast<uint64_t>(status),
                                  reinterpret_cast<uint64_t>(&count)) &&
            !status[0] && status[4] == 1, "handoff: queue survives without old memberships");
  uint32_t set = ipc::port_allocate(3);
  check(!ipc::port_insert_member(local, set) && !receive(set) && size == sizeof request &&
            out[3] == local && out[5] == request[5] && !ipc::peek(set, nullptr),
        "handoff: worker drains first request once");
  ipc::become_task(broker);
  ipc::task_destroy(worker, 205);
  check(!ipc::port_deallocate(dest) && !ipc::port_mod_refs(a, 3, -1) && !ipc::port_mod_refs(b, 3, -1),
        "handoff: release broker names");
}

int main() {
  shm::init();
  ipc::init(static_cast<int32_t>(getpid()));
  service_handoff();
  // TASK_BOOTSTRAP_PORT (Darwin task_special_ports.h). A standalone ctlookup
  // gets success with no name. An inherited right may die after the get.
  {
    constexpr int bootstrap = 4;
    const int self = ipc::current_task();
    uint32_t name = ~0u, type = 0;
    check(!ipc::special_port_get(self, bootstrap, &name) && name == 0, "standalone: no bootstrap");
    uint32_t local = ipc::port_allocate(1);  // private receive right, no server
    check(local && !ipc::special_port_set(self, bootstrap, local), "set private special port");
    int child = ipc::task_create_for_spawn(103, self);
    check(!ipc::special_port_set(self, bootstrap, 0), "clear parent special port");
    check(child >= 0 && !ipc::special_port_get(child, bootstrap, &name) && name == local &&
              !ipc::port_type(name, &type) && (type & ipc::TYPE_SEND),
          "child inherited a send right");
    if (child >= 0) ipc::task_destroy(child, 103);
    check(!ipc::port_mod_refs(local, 1, -1) && !ipc::port_type(name, &type) && type == ipc::TYPE_DEAD_NAME,
          "same name after receiver loss is no longer a send right");
    check(!ipc::port_deallocate(name), "release dead name");
  }
  uint32_t port = ipc::port_allocate(1);  // MACH_PORT_RIGHT_RECEIVE

  // Empty post-unlock batches on both sides of a handle-only batch. Cross
  // the inline limit so the last release also goes through the overflow list.
  {
    uint32_t p = ipc::port_allocate(1);
    check(p && !ipc::port_destruct(p, 0, 0) && !ipc::port_is_receive(p), "destruct idle receive right");
    const int self = ipc::current_task();
    const int child = ipc::task_create_for_spawn(204, self);
    if (child < 0) fatal("msgtest: no task for deferred releases");
    ipc::become_task(child);
    for (uint32_t i = 0; i < 17; ++i) ipc::kobject_port(mig::Kobj::kIoSurface, i);
    ipc::become_task(self);
    ipc::task_destroy(child, 204);
    bool once = true;
    for (int n : iosurface::released) once &= n == 1;
    check(once && ipc::port_is_receive(port), "handle-only teardown releases each surface once");
  }

  sender_test(port);
  Received virt = roundtrip(port, 1, 64);  // MACH_MSG_VIRTUAL_COPY
  check(virt.deallocate == 1, "virtual copy: receiver deallocates");

  Received phys = roundtrip(port, 0, 64);  // MACH_MSG_PHYSICAL_COPY
  check(phys.deallocate == 0, "physical copy: receiver keeps it");

  // A registry entry's port: one, whoever looks it up, until its last reference goes.
  {
    uint32_t a = ipc::io_object_port(7), b = ipc::io_object_port(7), c = ipc::io_object_port(8);
    uint64_t node = 0;
    check(a && a == b, "registry entry looked up again: the same name");
    check(c && c != a, "another entry: another name");
    check(ipc::kobject_of(b, &node) == mig::Kobj::kIoObject && node == 7, "the name is the entry's");
    ipc::port_deallocate(a);
    check(ipc::kobject_of(a, &node) == mig::Kobj::kIoObject, "released once, a reference is left");
    ipc::port_deallocate(a);
    check(ipc::kobject_of(a, nullptr) == mig::Kobj::kNone, "released twice, the name is gone");
    uint32_t d = ipc::io_object_port(7);
    check(d && ipc::kobject_of(d, &node) == mig::Kobj::kIoObject && node == 7, "looked up after that: a port again");
    // More lookups without a release than the table has ports (65536): fatal() ends this test
    // where each takes one.
    bool same = true;
    for (int i = 0; i < 100000; ++i) same &= ipc::io_object_port(7) == d;
    check(same, "100000 lookups without a release: still the one name");
  }
  // A node past the fixed table the entry ports were once kept in (8192): it is one port too.
  {
    uint32_t a = ipc::io_object_port(40000), b = ipc::io_object_port(40000);
    uint64_t node = 0;
    check(a && a == b, "a registry entry past 8192: one name too");
    check(ipc::kobject_of(b, &node) == mig::Kobj::kIoObject && node == 40000, "and it is the entry");
    ipc::port_deallocate(a);
    ipc::port_deallocate(b);
  }

  // A watcher wins the race with failed-spawn cleanup. The parent then
  // attempts to tear down the same slot after another child has taken it.
  int first = ipc::task_create_for_spawn(101, ipc::current_task());
  check(first >= 0, "allocate first task");
  if (first >= 0) {
    ipc::task_destroy(first, 101);
    int next = ipc::task_create_for_spawn(102, ipc::current_task());
    check(next == first, "reuse task slot");
    ipc::task_destroy(first, 101);
    check(ipc::pid_of_task(next) == 102 && ipc::task_port_name(next, 102) != 0,
          "late cleanup preserves the new task and its port");
    if (next >= 0) ipc::task_destroy(next, 102);
    check(ipc::pid_of_task(next) == -1, "current owner can retire task");
  }

  {
    // bsdthread_terminate ends the thread whose port its name stands for, and nothing else:
    // a semaphore under that name (the thread's own name let go of and reused) lives on.
    uint32_t sem = ipc::semaphore_create(0);
    ipc::kobject_destroy(sem);
    check(ipc::kobject_of(sem) == mig::Kobj::kSemaphore, "a semaphore outlives kobject_destroy");
    check(ipc::semaphore_signal(sem, false) == 0, "the semaphore still signals");
    check(ipc::semaphore_wait(sem, 0) == 0, "and its count is still there to take");
    check(ipc::semaphore_destroy(sem) == 0, "its owner can still destroy it");
    uint32_t thread = ipc::kobject_port(mig::Kobj::kThread, 0);
    const uint64_t key = ipc::kobject_key(thread, mig::Kobj::kThread);
    check(key && !ipc::kobject_key(thread, mig::Kobj::kSemaphore), "worker key requires the right kind");
    ipc::port_deallocate(thread);
    check(!ipc::kobject_key(thread, mig::Kobj::kThread), "key lookup did not retain a send right");
    thread = ipc::kobject_copyout_send(key, mig::Kobj::kThread);
    check(thread && ipc::kobject_key(thread, mig::Kobj::kThread) == key, "reminted worker keeps its key");
    ipc::kobject_destroy(thread);
    check(!ipc::kobject_key(thread, mig::Kobj::kThread), "dead worker has no key");
    check(ipc::kobject_of(thread) == mig::Kobj::kNone, "a thread's port dies with it");
  }

  // Handle-only kernel objects (kWorkInterval, kAuditSession) must drop their backing
  // port on last send-right release and on task teardown rather than leaking orphans.
  {
    uint32_t tsz = 0, inuse_before = 0, inuse_after = 0;
    check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_before),
          "port_space_basic_info baseline");
    for (mig::Kobj kind : {mig::Kobj::kWorkInterval, mig::Kobj::kAuditSession}) {
      uint32_t name = ipc::kobject_port(kind, 123);
      uint64_t data = 0;
      check(name != 0 && ipc::kobject_of(name, &data) == kind && data == 123,
            "handle kobject created with expected kind and data");
      check(ipc::audit_session_has_port(123) == (kind == mig::Kobj::kAuditSession),
            "only a live session port pins its audit session");
      check(ipc::port_deallocate(name) == 0, "handle kobject first deallocate succeeds");
      check(!ipc::audit_session_has_port(123), "last session right releases its pin");
      check(ipc::kobject_of(name) == mig::Kobj::kNone, "handle kobject invalid after deallocate");
      check(ipc::port_deallocate(name) != 0, "handle kobject name removed from namespace");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "handle kobject deallocate restores namespace inuse");

      name = ipc::kobject_port(kind, 456);
      check(name != 0 && ipc::port_mod_refs(name, 0 /*MACH_PORT_RIGHT_SEND*/, +1) == 0,
            "handle kobject retain send right");
      check(ipc::port_deallocate(name) == 0 && ipc::kobject_of(name, &data) == kind && data == 456,
            "handle kobject survives while extra send uref remains");
      check(ipc::port_mod_refs(name, 0 /*MACH_PORT_RIGHT_SEND*/, -1) == 0 &&
                ipc::kobject_of(name) == mig::Kobj::kNone,
            "handle kobject released when last send uref drops");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "handle kobject mod_refs(-1) restores namespace inuse");

      // Exceed kMaxPorts (65,536) independently for each object type.
      bool churn_ok = true;
      for (int i = 0; i < 66000; ++i) {
        uint32_t p = ipc::kobject_port(kind, static_cast<uint64_t>(i));
        if (!p || ipc::port_deallocate(p) != 0) {
          churn_ok = false;
          break;
        }
      }
      check(churn_ok, "66000 independent alloc+dealloc cycles without exhausting ports");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "independent churn leaves zero leaked namespace entries");
    }

    // Exercise task teardown with 70,000 unreleased handles (> kMaxPorts) across two tasks.
    const int orig = ipc::current_task();
    bool teardown_ok = true;
    int32_t cpid = 201;
    for (mig::Kobj kind : {mig::Kobj::kWorkInterval, mig::Kobj::kAuditSession}) {
      int ct = ipc::task_create_for_spawn(cpid, orig);
      if (ct < 0) {
        teardown_ok = false;
        break;
      }
      ipc::become_task(ct);
      for (int i = 0; i < 35000; ++i) {
        if (!ipc::kobject_port(kind, static_cast<uint64_t>(i))) {
          teardown_ok = false;
          break;
        }
      }
      ipc::become_task(orig);
      ipc::task_destroy(ct, cpid);
      if (ipc::pid_of_task(ct) != -1) teardown_ok = false;
      ++cpid;
    }
    check(teardown_ok, "task_destroy reclaims 70000 unreleased kWorkInterval/kAuditSession ports");
    check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
              inuse_after == inuse_before,
          "teardown leaves caller namespace intact");
  }

  // A signal has given the wait its answer by the time the semaphore is destroyed, whether or
  // not the waiter has run since. Only who was not signaled is terminated.
  check_sem_rounds(1, [](uint32_t sem) { ipc::semaphore_signal(sem, false); ipc::semaphore_destroy(sem); }, 1, 0,
                   "semaphore signaled, then destroyed: the waiter succeeds");
  check_sem_rounds(3, [](uint32_t sem) { ipc::semaphore_signal(sem, true); ipc::semaphore_destroy(sem); }, 3, 0,
                   "semaphore signaled for all, then destroyed: every waiter succeeds");
  check_sem_rounds(2, [](uint32_t sem) { ipc::semaphore_signal(sem, false); ipc::semaphore_destroy(sem); }, 1, 1,
                   "semaphore signaled once, then destroyed: one of two waiters succeeds");
  check_sem_rounds(2, [](uint32_t sem) { ipc::semaphore_destroy(sem); }, 0, 2,
                   "semaphore destroyed: its waiters are terminated");

  // A POSIX signal ends the wait, and a semaphore's signal after it is for the next one.
  {
    struct sigaction sa {};
    sa.sa_handler = [](int) {};  // no SA_RESTART
    sigaction(SIGUSR2, &sa, nullptr);
    static uint32_t sem;
    static std::atomic<bool> done;
    int bad = 0;
    for (int i = 0; i < 100; ++i) {
      sem = ipc::semaphore_create(0);
      done = false;
      pthread_t t;
      if (pthread_create(&t, nullptr, [](void*) -> void* {
            uint64_t r = ipc::semaphore_wait(sem, 3000000000ll);
            done = true;
            return reinterpret_cast<void*>(r);
          }, nullptr) != 0)
        fatal("msgtest: no thread");
      while (ipc::semaphore_waiters(sem) < 1) usleep(50);
      // Again until it is done: the first may come before the thread is asleep.
      while (!done) { pthread_kill(t, SIGUSR2); usleep(50); }
      void* r;
      pthread_join(t, &r);
      ipc::semaphore_signal(sem, false);
      bad += reinterpret_cast<uint64_t>(r) != 14 || ipc::semaphore_wait(sem, 0) != 0;
      ipc::semaphore_destroy(sem);
    }
    check(bad == 0, "a wait interrupted by a POSIX signal is aborted, and the next takes the semaphore's");
  }

  // Batched port-ready notification and receive_into queue state.
  {
    constexpr uint32_t message_size = 32;
    // The two hooks count apart: with a batch hook set, watch_main must not fall back to
    // the single hook, and the port set is empty at registration, so no direct call either.
    static std::atomic<int> batch_hits{0}, single_hits{0};
    static std::atomic<uint64_t> last_cookie{0};
    ipc::set_ready_batch_hook([](const uint64_t* cookies, int count) {
      if (count > 0) last_cookie.store(cookies[count - 1], std::memory_order_release);
      batch_hits.fetch_add(count, std::memory_order_release);
    });
    uint32_t pset = ipc::port_allocate(3);  // MACH_PORT_RIGHT_PORT_SET
    uint32_t m1 = ipc::port_allocate(1);
    uint32_t m2 = ipc::port_allocate(1);
    ipc::port_insert_member(m1, pset);
    ipc::port_insert_member(m2, pset);
    constexpr uint64_t current = 0x1feedfaceULL, stale = 0xfeedfaceULL;
    std::atomic<uint64_t> live{current};
    auto hook = [](uint64_t) { single_hits.fetch_add(1, std::memory_order_release); };
    ipc::set_ready_hook(pset, hook, current, &live);
    // Late removal and registration for the same slot must not replace the live hook.
    ipc::clear_ready_hook(pset, stale);
    ipc::set_ready_hook(pset, hook, stale, &live);

    trap::Ctx ctx{};
    for (uint32_t dest : {m1, m1, m2}) {
      uint8_t msg[message_size] = {};
      uint32_t bits = 20, sz = sizeof msg, id = 0x1111;
      memcpy(msg, &bits, 4);
      memcpy(msg + 4, &sz, 4);
      memcpy(msg + 8, &dest, 4);
      memcpy(msg + 20, &id, 4);
      ipc::MsgArgs a{};
      a.options = 1;
      a.bits = bits;
      a.send_size = sz;
      a.remote = dest;
      a.id = id;
      a.buf = reinterpret_cast<uint64_t>(msg);
      check(ipc::mach_msg(ctx, a) == ipc::MACH_MSG_SUCCESS, "send to pset member");
    }
    for (int w = 0; w < 50 && batch_hits.load(std::memory_order_acquire) == 0; ++w) usleep(2000);
    check(batch_hits.load(std::memory_order_acquire) >= 1 &&
              last_cookie.load(std::memory_order_acquire) == current,
          "batch ready hook delivered port-set readiness");
    check(single_hits.load(std::memory_order_acquire) == 0,
          "single ready hook unused while a batch hook is set");

    uint8_t rcv[64] = {};
    uint32_t osz = 0, omember = 0;
    bool omore = false;
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m1 && omore,
          "receive_into reports first member and remaining queue state");
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m1 && omore,
          "receive_into reports second member and remaining queue state");

    // A short kevent receive must leave the last message ready for retry. There is
    // no other queued message or new send to make the port set ready again.
    uint32_t header[6] = {}, needed = 0;
    constexpr uint64_t large = 2 | 4 | 8;  // MACH_RCV_MSG | MACH_RCV_LARGE | MACH_RCV_LARGE_IDENTITY
    omore = false;
    check(ipc::receive_into(pset, large, reinterpret_cast<uint64_t>(header), sizeof header, &needed,
                            &omember, &omore) == ipc::MACH_RCV_TOO_LARGE &&
              omore && omember == m2 && header[3] == m2 && header[1] == needed && needed >= message_size,
          "short receive reports required size and keeps the last port-set member ready");
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m2 && !omore,
          "receive_into reports final member and drained state");
    ipc::clear_ready_hook(pset, current);
  }

  // mk_timer_arm must still kick timer_main after CNTVCT_EL0 advances across suspend
  // (both when the cached deadline elapsed and when partial suspend leaves mono behind).
  {
    constexpr uint64_t kHz = 24000000ull;
    auto mono_ms = []() {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      return static_cast<uint64_t>(ts.tv_sec) * 1000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
    };
    uint32_t t1 = ipc::mk_timer_create();
    uint32_t t2 = ipc::mk_timer_create();
    check(t1 != 0 && t2 != 0, "create mk_timers");

    // Case 1: full elapsed cached deadline across suspend.
    g_test_abs_time.store(100 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t1, 160 * kHz) == 0, "arm long timer before suspend");
    usleep(20000);
    // Simulate 120s suspend jump in hardware counter while CLOCK_MONOTONIC stayed frozen.
    g_test_abs_time.store(220 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t2, 220 * kHz + kHz / 100) == 0, "arm short timer after full suspend");
    usleep(15000);
    g_test_abs_time.store(220 * kHz + kHz / 50, std::memory_order_release);
    bool fired = false;
    for (int w = 0; w < 100; ++w) {
      uint32_t sz = 0;
      if (ipc::peek(t2, &sz) && sz > 0) { fired = true; break; }
      usleep(5000);
    }
    check(fired, "short timer after suspend fires promptly despite stale deadline");
    uint8_t drain[128];
    uint32_t osz = 0;
    ipc::receive_into(t1, 2 | 0x100 /*RCV_TIMEOUT*/, reinterpret_cast<uint64_t>(drain), sizeof drain, &osz);
    ipc::receive_into(t2, 2 | 0x100 /*RCV_TIMEOUT*/, reinterpret_cast<uint64_t>(drain), sizeof drain, &osz);

    // Case 2: partial suspend jump (cached cntvct deadline > new cntvct deadline, but mono wake > want).
    g_test_abs_time.store(300 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t1, 300 * kHz + (kHz / 5)) == 0, "arm 200ms timer before partial suspend");
    usleep(20000);
    uint64_t t_arm = mono_ms();
    g_test_abs_time.store(300 * kHz + (kHz * 150 / 1000), std::memory_order_release);
    // +80ms from jumped time = 300.23s (> 300.20s cached), yet only 80ms away vs 180ms mono remaining.
    check(ipc::mk_timer_arm(t2, 300 * kHz + (kHz * 230 / 1000)) == 0, "arm timer after partial suspend");
    usleep(85000);
    g_test_abs_time.store(300 * kHz + (kHz * 235 / 1000), std::memory_order_release);
    fired = false;
    for (int w = 0; w < 40; ++w) {
      uint32_t sz = 0;
      if (ipc::peek(t2, &sz) && sz > 0) { fired = true; break; }
      usleep(2000);
    }
    uint64_t elapsed_ms = mono_ms() - t_arm;
    check(fired && elapsed_ms < 160, "partial-suspend skew wakes on CLOCK_MONOTONIC bound");
    ipc::mk_timer_destroy(t1);
    ipc::mk_timer_destroy(t2);
  }

  // Fill the small timer list twice. An unarmed survivor must still be
  // delivered after the overflow scan compacts back to the small list.
  {
    auto fire = [](uint32_t name) {
      if (ipc::mk_timer_arm(name, commpage::absolute_time())) return false;
      uint32_t size = 0;
      for (int i = 0; i < 100 && !ipc::peek(name, &size); ++i) usleep(5000);
      uint8_t buf[128];
      return !ipc::receive_into(name, 2, reinterpret_cast<uint64_t>(buf), sizeof buf, &size) &&
             !ipc::peek(name, &size);
    };
    uint32_t first = ipc::mk_timer_create();
    for (int round = 0; round < 2; ++round) {
      uint32_t burst[256];
      for (auto& t : burst) t = ipc::mk_timer_create();
      check(fire(burst[255]), "timer beyond short list fires once");
      check(fire(first), "first timer survives overflow");
      for (int i = 0; i < 255; ++i) ipc::mk_timer_destroy(burst[i]);
      check(fire(burst[255]), "last timer survives compaction");
      check(fire(first), "unarmed survivor can be rearmed");
      ipc::mk_timer_destroy(burst[255]);
    }
    ipc::mk_timer_destroy(first);
  }

  // Without MACH_RCV_LARGE a short receive discards the message. Check the
  // suffix now, but not at the expense of earlier members on the next call.
  {
    uint32_t set = ipc::port_allocate(3);
    uint32_t a = ipc::port_allocate(1), b = ipc::port_allocate(1), c = ipc::port_allocate(1);
    for (uint32_t p : {a, b, c}) check(!ipc::port_insert_member(p, set), "add port-set member");
    auto send = [&](uint32_t p) {
      uint32_t msg[6] = {20, 24, p, 0, 0, 71};
      check(!ipc::kernel_send(p, 20, reinterpret_cast<uint8_t*>(msg), sizeof msg), "queue port-set message");
    };
    uint32_t buf[16]{}, size = 0, member = 0;
    bool more = false;
    auto receive = [&](uint32_t cap) {
      return ipc::receive_into(set, 2, reinterpret_cast<uint64_t>(buf), cap, &size, &member, &more);
    };
    send(c);
    send(b);
    check(receive(16) == ipc::MACH_RCV_TOO_LARGE && member == b && more, "discard finds next member");
    send(a);
    check(!receive(sizeof buf) && member == a && more, "new receive rechecks earlier members");
    check(!receive(sizeof buf) && member == c && !more, "last member drains set");
  }

  if (failures) {
    fprintf(stderr, "msgtest: %d failed\n", failures);
    return 1;
  }
  printf("msgtest: all ok\n");
  return 0;
}
