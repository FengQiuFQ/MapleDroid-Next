// SPDX-License-Identifier: GPL-3.0-or-later
// Link the real event collector with a synchronous IPC double. Run the competing
// collector exactly where a Mach lookup releases the event lock, without sleeps.
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "../../kernel/ipc.h"
#include "../../kernel/kevent.h"
#include "../../kernel/log.h"
#include "../../kernel/threads.h"

namespace {
using namespace idroid;
struct Event {
  uint64_t id;
  int16_t filter;
  uint16_t flags;
  int32_t qos;
  uint64_t udata;
  uint32_t fflags, xflags;
  int64_t data;
  uint64_t ext[4];
};
static_assert(sizeof(Event) == 72);
struct Batch {
  uint64_t id;
  Event events[16];
};
constexpr uint32_t kSelf = 0x103, kOther = 0x207;
constexpr int32_t kManager = 0x02000000;
unsigned requests[2], failures;
ipc::ReadyHook ready;
uint64_t token;
void (*on_peek)();
bool message;
bool fake_receive, another_message;

void check(bool ok, const char* what) {
  if (!ok) {
    ++failures;
    fprintf(stderr, "FAIL: %s\n", what);
  }
}

int serve(uint64_t id, uint32_t thread, Event* changes, int count, Batch& batch, bool returning = false) {
  uint64_t left;
  return kevent::workloop_collect(id, reinterpret_cast<uint64_t>(changes), count,
      reinterpret_cast<uint64_t>(batch.events), 0, 0, &left, returning, thread);
}

void interleave() {
  Batch other{};
  Event trigger{99, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  check(serve(2, kOther, &trigger, 1, other) == 1 && other.events[0].id == 99, "other workloop");
}

void handoff() {
  Batch batch{};
  Event changes[] = {{69, -8, 1, 0x400, 0, 0, 0, 0, {}},
                     {71, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}}};
  check(serve(3, kSelf, changes, 1, batch) == 0, "register empty port");
  changes[0].flags = 4;
  // EV_ENABLE drops the lock to check the port before collection starts.
  // Another worker takes this very queue and keeps it across the upcall.
  on_peek = [] {
    Batch other{};
    Event first{70, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
    check(serve(3, kOther, &first, 1, other) == 1 && other.events[0].id == 70, "new servicer");
  };
  check(serve(3, kSelf, changes, 2, batch) == 0 && !on_peek, "respect servicer acquired during changes");
  constexpr uint32_t rebound = 0x30b;
  kevent::workloop_rebind_thread(3, kOther, rebound);
  check(serve(3, kOther, nullptr, 0, batch) == 0, "old port cannot drain after rebind");
  check(serve(3, rebound, nullptr, 0, batch, true) == 1 && batch.events[0].id == 71,
        "rebound servicer drains pending work");
  changes[0].flags = 2;
  check(serve(3, rebound, changes, 1, batch, true) == 0, "empty return releases service");
  check(serve(3, kSelf, changes + 1, 1, batch) == 1 && batch.events[0].id == 71,
        "another worker can take the idle queue");
  check(serve(3, kSelf, nullptr, 0, batch, true) == 0, "release final servicer");
}

void ownership(uint32_t owner, bool overlap, bool expected) {
  static uint64_t id = 10;
  ++id;
  uint64_t state = owner;
  // Insert the port last so the scan visits it before NOTE_WL_THREAD_REQUEST.
  Event changes[] = {
      {id, -17, 1, 0x400, 0, 1, 0, 0, {0, reinterpret_cast<uint64_t>(&state), 0, 0}},
      {id + 100, -8, 1, 0x400, 0, 0, 0, 0, {}}};
  Batch result{};
  on_peek = overlap ? interleave : nullptr;
  int n = serve(id, kSelf, changes, 2, result);
  check(!on_peek, "port scanned");
  check(expected ? n == 1 && result.events[0].id == id : n == 0,
        expected ? "deliver to serving owner" : "defer for foreign owner");
  // Withdraw both registrations before their state goes out of scope.
  for (auto& change : changes) change.flags = 2;
  check(serve(id, kSelf, changes, 2, result) == 0, "withdraw");
}

void foreign_request() {
  // Discover the owner separately. The request itself has no state word
  // for produce() to check and must be deferred by the collector.
  uint64_t owner = kOther;
  Event changes[] = {
      {84, -17, 0, 0, 0, 0x80, 0, 0, {0, reinterpret_cast<uint64_t>(&owner), 0, 0}},
      {84, -17, 1, 0x400, 0, 1, 0, 0, {}},
      {85, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}}};
  Batch batch{};
  check(serve(84, kSelf, changes, 3, batch) == 1 && batch.events[0].id == 85,
        "foreign ownership still allows other events");
  check(serve(84, kSelf, nullptr, 0, batch, true) == 0, "foreign request remains deferred");
  check(serve(84, kOther, nullptr, 0, batch) == 1 && batch.events[0].id == 84,
        "owner receives deferred request");
  changes[1].flags = 2;
  check(serve(84, kOther, changes + 1, 1, batch, true) == 0, "withdraw owner request");
}

void recycled_request() {
  // Discover a foreign owner, then look up a Mach message while this
  // workloop's thread request must wait. The lookup releases the lock.
  uint64_t owner = kOther;
  Event changes[] = {
      {81, -17, 1, 0x400, 0, 0x81, 0, 0, {0, reinterpret_cast<uint64_t>(&owner), 0, 0}},
      {82, -8, 1, 0x400, 0, 0, 0, 0, {}}};
  unsigned before = requests[0];
  on_peek = [] {
    Batch other{};
    Event remove{81, -17, 2, 0x400, 0, 1, 0, 0, {}};
    check(serve(81, kOther, &remove, 1, other) == 0, "withdraw deferred request during lookup");
    // The freed slot now belongs to a triggered but disabled workqueue
    // registration. Returning from the workloop must not enable it.
    Event replacement{83, -10, 0x19, 0x400, 0, 0x01000000, 0, 0, {}};
    kevent::workq_apply(reinterpret_cast<uint64_t>(&replacement), 1);
    check(!kevent::workq_pending(false), "replacement starts disabled");
  };
  Batch batch{};
  check(serve(81, kSelf, changes, 2, batch) == 0 && !on_peek, "finish foreign-owned lookup");
  check(!kevent::workq_pending(false) && requests[0] == before, "reused slot stays disabled");
  Event enable{83, -10, 4, 0x400, 0, 0, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&enable), 1);
  check(requests[0] == before + 1, "explicit enable wakes one worker");
  bool pending = true;
  uint64_t left;
  int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(batch.events), 0, 0, &left, false, &pending);
  check(n == 1 && batch.events[0].id == 83 && !pending, "replacement delivered exactly once");
  changes[1].flags = 2;
  check(serve(81, kSelf, changes + 1, 1, batch) == 0, "remove lookup port");
}

void busy() {
  unsigned before = requests[0];
  for (int i = 0; i < 64; ++i) ready(token);  // burst on the port being inspected
  check(requests[0] == before, "no worker request for a busy port");
  check(!kevent::workq_pending(false), "no empty rescan for a busy port");
}

void busy_with_other_work() {
  busy();
  unsigned before = requests[0];
  Event other{52, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&other), 1);
  check(requests[0] == before + 1 && kevent::workq_pending(false), "unrelated work still wakes");
  check(!kevent::workq_pending(true), "manager isolation");
}

// A full batch (128) of ports that are found empty delivers nothing; the event behind it,
// whose wakeup is spent, is still delivered by the same collection.
void batch() {
  Event user{200, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&user), 1);  // head-inserted: last scanned
  Event ports[130]{};
  for (unsigned i = 0; i < 130; ++i) ports[i] = {300 + i, -8, 1, 0x400, 0, 0, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(ports), 130);
  Event events[16]{};
  uint64_t left;
  int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, false, nullptr);
  check(n == 1 && events[0].id == 200, "event behind a batch of empty ports");
  for (auto& port : ports) port.flags = 2;
  kevent::workq_apply(reinterpret_cast<uint64_t>(ports), 130);
  check(!kevent::workq_pending(false), "batch drained");
}

// A thread request without a debounce word can only be deferred by the
// collector. Discover its owner during the first (unlocked) port lookup.
void batch_owner() {
  Event changes[129]{{86, -17, 1, 0x400, 0, 1, 0, 0, {}}};
  for (unsigned i = 1; i < 129; ++i) changes[i] = {600 + i, -8, 1, 0x400, 0, 0, 0, 0, {}};
  on_peek = [] {
    uint64_t owner = kOther;
    Event discover{86, -17, 0, 0, 0, 0x80, 0, 0, {0, reinterpret_cast<uint64_t>(&owner), 0, 0}};
    Batch other{};
    check(!serve(86, kOther, &discover, 1, other), "discover owner during scan");
  };
  Batch batch{};
  check(!serve(86, kSelf, changes, 129, batch) && !on_peek, "rescan defers to newly discovered owner");
  check(serve(86, kOther, nullptr, 0, batch) == 1 && batch.events[0].id == 86,
        "new owner receives thread request");
}

void post_ports(unsigned first, unsigned count) {
  for (unsigned i = 0; i < count; ++i) {
    Event port{first + i, -8, 1, 0x400, 0, 0, 0, 0, {}};
    kevent::workq_apply(reinterpret_cast<uint64_t>(&port), 1);
  }
}

void batch_interleavings() {
  Event events[16]{};
  uint64_t left;
  bool pending = true;
  auto drain = [&] {
    return kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, false, &pending);
  };
  kevent::reset_after_fork(false);
  // The first scan sees slots 128..1. Exec installs a new queue in the
  // same slot and a one-shot in slot 0, outside that candidate array.
  post_ports(800, 129);
  on_peek = [] {
    kevent::reset_after_fork(false);
    Event replacement{940, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
    kevent::workq_apply(reinterpret_cast<uint64_t>(&replacement), 1);
  };
  check(!drain() && !pending && !on_peek, "old collector stops at exec");
  check(drain() == 1 && events[0].id == 940 && !pending, "replacement queue retains its one-shot");

  kevent::reset_after_fork(false);
  post_ports(1000, 128);
  on_peek = [] { post_ports(1200, 128); };
  check(!drain() && pending && !on_peek, "arrival cannot extend the original full scan indefinitely");
  check(!drain() && !pending, "next worker drains the refill");
}

void workq() {
  Event changes[] = {{51, -8, 1, 0x400, 0, 0, 0, 0, {}},
                     {53, -10, 0x11, kManager, 0, 0x01000000, 0, 0, {}}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(changes), 2);
  Event events[16]{};
  uint64_t left;
  auto drain = [&](bool manager) {
    bool pending = false;
    int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, manager,
                                  manager ? nullptr : &pending);
    if (!manager) check(pending == kevent::workq_pending(false), "pending snapshot");
    return n;
  };
  check(requests[1] == 1 && drain(true) == 1 && events[0].id == 53, "manager delivery");
  on_peek = busy;
  check(drain(false) == 0 && !on_peek, "empty Mach lookup");
  check(kevent::workq_pending(false), "busy port rechecked after its producer finishes");
  on_peek = busy_with_other_work;
  check(drain(false) == 0 && !on_peek, "arrival while busy");
  check(kevent::workq_pending(false), "rescan after lookup");
  message = true;
  check(drain(false) == 2 && events[0].id == 52 && events[1].id == 51,
        "deliver unrelated work and the pending port");
  message = false;
  check(drain(false) == 0, "clear level readiness");
  check(!kevent::workq_pending(false), "queue drained");

  // This arrival does not reactivate the busy knote. The original candidate
  // list cannot tell the worker about the new registration.
  ready(token);
  on_peek = [] {
    Event other{54, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
    kevent::workq_apply(reinterpret_cast<uint64_t>(&other), 1);
  };
  check(drain(false) == 0 && !on_peek && kevent::workq_pending(false), "new work during Mach lookup");
  check(drain(false) == 1 && events[0].id == 54, "deliver later arrival once");

  // Unlike an EV_CLEAR event, a level stays deliverable after its busy
  // producer finishes even without a second activation.
  Event level{55, -10, 1, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&level), 1);
  check(drain(false) == 1 && kevent::workq_pending(false), "level remains ready");
  level.flags = 2;
  kevent::workq_apply(reinterpret_cast<uint64_t>(&level), 1);
  check(drain(false) == 0 && !kevent::workq_pending(false), "level deleted");

  Event burst[17]{};
  for (unsigned i = 0; i < 17; ++i) burst[i] = {100 + i, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(burst), 17);
  check(drain(false) == 16 && kevent::workq_pending(false), "full batch with work remaining");
  check(drain(false) == 1 && !kevent::workq_pending(false), "last worker drains remainder");

  Event large[129]{};
  for (unsigned i = 0; i < 129; ++i) large[i] = {200 + i, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(large), 129);
  for (int i = 0; i < 8; ++i) check(drain(false) == 16, "candidate list rollover");
  check(drain(false) == 1 && !kevent::workq_pending(false), "rollover drains exactly once");
  kevent::workq_apply(reinterpret_cast<uint64_t>(burst), 16);
  check(drain(false) == 16 && !kevent::workq_pending(false), "exact batch exhausts the queue");

  uint32_t buffer[32]{};
  Event port{5000, -8, 1, 0x400, 0, 2, 0, 0, {reinterpret_cast<uint64_t>(buffer), sizeof buffer}};
  fake_receive = another_message = true;
  kevent::workq_apply(reinterpret_cast<uint64_t>(&port), 1);
  check(drain(false) == 1 && events[0].ext[1] == 24 && buffer[2] == port.id && kevent::workq_pending(false),
        "Mach receive reports another message without an activation");
  check(drain(false) == 1 && !kevent::workq_pending(false), "final Mach receive drains the queue");
  ready(token);
  on_peek = busy_with_other_work;
  check(drain(false) == 1 && !on_peek && kevent::workq_pending(false), "activation during Mach receive");
  check(drain(false) == 2 && !kevent::workq_pending(false), "new work and reactivation both delivered");
}

// Optional timing mode. Register inactive knotes once and repeatedly deliver
// a single Mach notification through the real workqueue collector. The IPC
// double returns immediately. Registration, logging and setup are untimed.
void measure() {
  fake_receive = true;
  uint32_t buffer[32]{};
  Event port{5000, -8, 1, 0x400, 0, 2, 0, 0, {reinterpret_cast<uint64_t>(buffer), sizeof buffer}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&port), 1);
  Event events[16]{};
  uint64_t left;
  bool pending = false;
  unsigned registered = 1;
  for (unsigned total : {1u, 32u, 256u, 1024u}) {
    while (registered < total) {
      Event idle{6000 + registered++, -10, 1, 0x400, 0, 0, 0, 0, {}};
      kevent::workq_apply(reinterpret_cast<uint64_t>(&idle), 1);
    }
    auto collect = [&] {
      ready(token);
      int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, false, &pending);
      if (n != 1 || pending || events[0].id != port.id || events[0].ext[1] != 24) std::abort();
    };
    for (int i = 0; i < 200; ++i) collect();
    constexpr unsigned loops = 10000;
    auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < loops; ++i) collect();
    double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    printf("%u,%u,%.2f\n", total, loops, ns / loops);
  }
}
// Hold a close at the point where the host can block in SO_LINGER. A
// different descriptor must proceed before the close returns. No network I/O.
void independent_close() {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) std::abort();
  linger option{1, 30};
  if (setsockopt(pair[0], SOL_SOCKET, SO_LINGER, &option, sizeof option)) std::abort();
  std::thread worker;
  {
    kevent::FdChange closing(-1, pair[0]);
    if (kevent::fd_closed(pair[0])) std::abort();
    closing.retired();
    worker = std::thread([&] {
      { kevent::FdChange invalid(-1, -1); }  // Not an exec barrier.
      int copy;
      {
        kevent::FdChange duplicate(pair[1], -1);
        copy = dup(pair[1]);
        if (copy < 0) std::abort();
        kevent::fd_duplicated(pair[1], copy);
      }
      {
        kevent::FdChange other(-1, copy);
        if (kevent::fd_closed(copy) || close(copy)) std::abort();
      }
      // In-place exec must not wait for the host close or discard the
      // still-live reservation that the closing thread will unlink.
      kevent::reset_after_fork(/*forked=*/false);
      send(pair[1], "x", 1, MSG_NOSIGNAL);
    });
    pollfd ready{pair[0], POLLIN, 0};
    check(poll(&ready, 1, 2000) == 1 && (ready.revents & POLLIN), "dup/close and exec reset during linger");
    close(pair[0]);
  }
  worker.join();
  close(pair[1]);
}
}  // namespace

namespace idroid {
uint32_t g_log_mask;
void logf(const char*, ...) {}
ThreadHost* current_thread() { return nullptr; }
int create_host_thread(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*) { std::abort(); }
namespace shm {
bool wait(std::atomic<uint32_t>*, uint32_t, int64_t, bool*) { std::abort(); }
}
namespace commpage { uint64_t absolute_time() { return 0; } }
namespace darwin { int err(int e) { return e; } }
namespace trap {
bool necp_has_route_watch() { std::abort(); }
void necp_route_event() { std::abort(); }
void necp_route_tick() { std::abort(); }
}
namespace proc {
std::atomic<uint32_t>* events_word() { std::abort(); }
bool poll_children() { std::abort(); }
int32_t self_pid() { return 100; }
bool event_state(int32_t, uint32_t*, uint32_t*, bool*, int32_t*) { return false; }
}  // namespace proc
namespace threads {
void workloop_request(uint64_t, int32_t) {}
void kevent_request(bool manager) { ++requests[manager]; }
}
namespace ipc {
void set_ready_batch_hook(ReadyBatchHook) {}
static void post(ReadyHook hook, uint64_t cookie) {
  ready = hook;
  token = cookie;
  ready(token);
}
void set_ready_hook(uint32_t, ReadyHook hook, uint64_t cookie) { post(hook, cookie); }
void clear_ready_hook(uint32_t) {}
// Also exercise this test when stacked with Maple #22's registration cookies.
uint64_t set_ready_hook(uint32_t, ReadyHook hook, uint64_t cookie, const std::atomic<uint64_t>*) {
  post(hook, cookie);
  return 1;
}
void clear_ready_hook(uint32_t, uint64_t) {}
bool peek(uint32_t, uint32_t*, uint32_t*, uint64_t key) {
  if (key != 1) std::abort();
  if (auto run = on_peek) {
    on_peek = nullptr;
    run();
  }
  return message;
}
bool rearm_ready_hook(uint32_t name, uint64_t key, uint64_t, const std::atomic<uint64_t>&) {
  return peek(name, nullptr, nullptr, key);
}
uint64_t receive_into(uint32_t name, uint64_t, uint64_t buf, uint32_t cap,
                      uint32_t* got, uint32_t* member, bool* more, uint64_t key) {
  if (!fake_receive || cap < 24 || key != 1) std::abort();
  uint32_t header[6]{20, 24, name, 0, 0, 0};
  std::memcpy(reinterpret_cast<void*>(buf), header, sizeof header);
  *member = name;
  *got = sizeof header;
  *more = another_message;
  another_message = false;
  if (auto run = on_peek) {
    on_peek = nullptr;
    run();
  }
  return 0;
}
}  // namespace ipc
}  // namespace idroid

int main(int argc, char** argv) {
  if (argc == 2 && !std::strcmp(argv[1], "--bench")) {
    measure();
    return 0;
  }
  independent_close();
  ownership(kSelf, false, true);
  ownership(kSelf, true, true);
  ownership(kOther, true, false);
  ownership(0, true, true);
  handoff();
  foreign_request();
  recycled_request();
  workq();
  batch();
  batch_owner();
  batch_interleavings();
  if (failures) return 1;
  puts("kevent: workloop ownership and workqueue rescan passed");
}
