// SPDX-License-Identifier: GPL-3.0-or-later

// Host test verifying that kevent's timer_main thread sleeps with zero periodic
// wakeups when no EVFILT_TIMER, active workloop, or NECP route watch is armed,
// while still firing timers, workloop watchdog recovery, and NECP route ticks.
#include <dirent.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../kernel/commpage.h"
#include "../../kernel/darwin.h"
#include "../../kernel/ipc.h"
#include "../../kernel/kevent.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"
#include "../../kernel/threads.h"
#include "../../kernel/trap.h"

namespace idroid {

ThreadHost* current_thread() { return nullptr; }

static std::atomic<int> helpers{0};
static int fail_starts;
int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg) {
  if (fail_starts) {
    --fail_starts;
    return EAGAIN;
  }
  int err = pthread_create(t, attr, main, arg);
  if (!err) ++helpers;
  return err;
}

namespace ipc {
bool peek(uint32_t, uint32_t*, uint32_t*, uint64_t) { return false; }
bool rearm_ready_hook(uint32_t, uint64_t, uint64_t, const std::atomic<uint64_t>&) { return false; }
uint64_t receive_into(uint32_t, uint64_t, uint64_t, uint32_t, uint32_t*, uint32_t*, bool*, uint64_t) { return 0; }
uint64_t set_ready_hook(uint32_t, ReadyHook, uint64_t, const std::atomic<uint64_t>*) { return 1; }
void set_ready_batch_hook(ReadyBatchHook) {}
void clear_ready_hook(uint32_t, uint64_t) {}
}  // namespace ipc

namespace proc {
static std::atomic<uint32_t> g_proc_events{0};
static std::atomic<uint32_t> g_child_scans{0}, g_execs{0};
static int32_t pid = 100;
int32_t self_pid() { return pid; }
std::atomic<uint32_t>* events_word() { return &g_proc_events; }
bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status) {
  if (pid != 101) return false;
  *execs = g_execs.load();
  *forks = 0;
  *exited = false;
  *status = 0;
  return true;
}
bool poll_children() {
  ++g_child_scans;
  return false;
}
}  // namespace proc

namespace threads {
static std::atomic<int> g_wl_requests{0};
static std::atomic<uint64_t> g_last_wl_id{0};
void kevent_request(bool) {}
void workloop_request(uint64_t id, int32_t) {
  g_last_wl_id.store(id, std::memory_order_release);
  g_wl_requests.fetch_add(1, std::memory_order_acq_rel);
}
}  // namespace threads

namespace trap {
static std::atomic<bool> g_necp_watch{false};
static std::atomic<int> g_necp_ticks{0};
bool necp_has_route_watch() { return g_necp_watch.load(std::memory_order_acquire); }
void necp_route_event() {}
void necp_route_tick() { g_necp_ticks.fetch_add(1, std::memory_order_acq_rel); }
}  // namespace trap

}  // namespace idroid

namespace {

int failures;

void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

uint64_t total_other_thread_vcs() {
  const int self = static_cast<int>(syscall(SYS_gettid));
  DIR* d = opendir("/proc/self/task");
  if (!d) return 0;
  uint64_t sum = 0;
  while (dirent* e = readdir(d)) {
    int tid = atoi(e->d_name);
    if (tid <= 0 || tid == self) continue;
    char path[64];
    snprintf(path, sizeof path, "/proc/self/task/%d/status", tid);
    FILE* f = fopen(path, "r");
    if (!f) continue;
    char line[256];
    while (fgets(line, sizeof line, f)) {
      unsigned long long v = 0;
      if (sscanf(line, "voluntary_ctxt_switches:\t%llu", &v) == 1) {
        sum += v;
        break;
      }
    }
    fclose(f);
  }
  closedir(d);
  return sum;
}

void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, nullptr);
}

// Darwin struct kevent64_s (48 bytes) for kevent64 (syscall 369).
struct Kevent64 {
  uint64_t ident;
  int16_t filter;
  uint16_t flags;
  uint32_t fflags;
  int64_t data;
  uint64_t udata;
  uint64_t ext[2];
};

// Darwin struct kevent_qos_s (72 bytes) for kevent_id (syscall 374).
struct KeventQos {
  uint64_t ident;
  int16_t filter;
  uint16_t flags;
  int32_t qos;
  uint64_t udata;
  uint32_t fflags;
  uint32_t xflags;
  int64_t data;
  uint64_t ext[4];
};

struct DarwinTimespec {
  int64_t sec;
  int64_t nsec;
};

// Leave part of a TCP response unread. There is no second send to
// rescue a reader that loses readiness on an explicit enable.
void tcp_rearm(uint64_t kq) {
  using namespace idroid;
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  int client = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof addr;
  int peer = -1;
  auto exercise = [&] {
    if (client < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), len) ||
        getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len) || listen(listener, 1))
      return false;
    kevent::socket_waiting(client);
    constexpr int16_t read_filter = -1, write_filter = -2;
    constexpr uint16_t add_clear = 0x21, enable = 0x04;
    auto step = [&](int16_t filter, uint16_t flags, int16_t expected) {
      Kevent64 change{}, event{};
      change.ident = client;
      change.filter = filter;
      change.flags = flags;
      DarwinTimespec timeout{expected ? 1 : 0, expected ? 0 : 30000000};
      trap::Ctx ctx{};
      uint64_t args[8] = {kq, reinterpret_cast<uint64_t>(&change), flags ? 1u : 0u,
                          reinterpret_cast<uint64_t>(&event), 1, 0, reinterpret_cast<uint64_t>(&timeout)};
      auto r = kevent::kevent(ctx, 369, args);
      if (r.err || !expected) return !r.err && !r.v0;
      return r.v0 == 1 && event.ident == change.ident && event.filter == expected &&
             !(event.flags & 0xc000) && event.data > 0;
    };
    if (!step(write_filter, add_clear, 0) || !step(write_filter, enable, 0) ||
        connect(client, reinterpret_cast<sockaddr*>(&addr), len)) return false;
    kevent::socket_ready(client);
    peer = accept(listener, nullptr, nullptr);
    if (peer < 0 || !step(0, 0, write_filter) || write(peer, "ab", 2) != 2 ||
        !step(read_filter, add_clear, read_filter)) return false;
    char byte;
    if (recv(client, &byte, 1, MSG_DONTWAIT) != 1 || byte != 'a') return false;
    check(step(read_filter, enable, read_filter), "EV_ENABLE resamples an unread TCP response");
    check(step(write_filter, add_clear, write_filter), "EV_ADD resamples writable TCP independently");
    check(step(0, 0, 0), "explicit TCP rearm does not replay the other filter");
    return recv(client, &byte, 1, MSG_DONTWAIT) == 1 && byte == 'b' && step(read_filter, enable, 0);
  };
  check(exercise(), "TCP edges stay quiet before connect and after draining the response");
  if (client >= 0) {
    kevent::fd_closed(client);
    close(client);
  }
  if (peer >= 0) close(peer);
  if (listener >= 0) close(listener);
}

// Return buffers hold 16 events. The last two watches must survive even
// when all 18 attempts to create the watcher fail in this batch.
bool overflow_watches(bool workloop) {
  using namespace idroid;
  if (kevent::kqueue_create().err) return false;
  KeventQos changes[19]{};
  for (int i = 0; i < 18; ++i) {
    changes[i].ident = 101;
    changes[i].filter = -5;
    changes[i].flags = 0x101;  // EV_ADD | EV_UDATA_SPECIFIC
    changes[i].udata = i;
    changes[i].fflags = 0x20000000;
  }
  changes[18].ident = 42;
  changes[18].filter = -10;
  changes[18].flags = 0x11;
  changes[18].fflags = 0x01000000;
  struct { uint64_t id; KeventQos events[16]; } batch{};
  auto collect = [&](int n) {
    uint64_t left = 0, input = reinterpret_cast<uint64_t>(changes), output = reinterpret_cast<uint64_t>(batch.events);
    return workloop ? kevent::workloop_collect(49, input, n, output, 0, 0, &left, true, 0x203)
                    : kevent::workq_collect(input, n, output, 0, 0, &left, false);
  };
  fail_starts = 18;
  if (collect(19) != 16) return false;
  for (int i = 0; i < 16; ++i) {
    const auto& e = batch.events[i];
    if (!(e.flags & 0x4000) || e.data != darwin::EAGAIN_ || e.udata != static_cast<uint64_t>(i)) return false;
  }
  ++proc::g_execs;
  shm::wake_all(&proc::g_proc_events);
  unsigned seen = 0;
  for (int tries = 0; tries < 100 && seen != 7; ++tries) {
    sleep_ms(10);
    int n = collect(0);
    for (int i = 0; i < n; ++i) {
      const auto& e = batch.events[i];
      if (e.filter == -10 && e.ident == 42) seen |= 4;
      else if (e.filter == -5 && e.fflags == 0x20000000 && (e.udata == 16 || e.udata == 17))
        seen |= 1u << (e.udata - 16);
      else return false;
    }
  }
  return seen == 7 && collect(0) == 0;
}

}  // namespace

int main() {
  using namespace idroid;
  // Run cases requiring fresh process state before starting any threads.
  for (int role : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}) {
    pid_t child = fork();
    if (!child) {
      if (role == 9 || role == 10) {
        if (kevent::kqueue_create().err || helpers != 2) _exit(2);
        kevent::reset_after_fork(/*forked=*/false);
        // No new queue syscall between exec and the first child.
        if (role == 10) fail_starts = 1;
        kevent::watch_processes();
        for (int i = 0; i < 100 && (!proc::g_child_scans.load() || helpers < 3); ++i) sleep_ms(10);
        if (!proc::g_child_scans.load() || helpers != 3) _exit(7);
        // Reopen epoll, not another timer or process watcher.
        _exit(!kevent::kqueue_create().err && helpers == 4 ? 0 : 8);
      }
      if (role >= 7) _exit(overflow_watches(role == 8) ? 0 : 6);
      if (role == 5) {
        // kevent_id can install an EVFILT_PROC before any ordinary kqueue.
        KeventQos ch{};
        ch.ident = 101;
        ch.filter = -5;
        ch.flags = 1;
        ch.fflags = 0x20000000;
        trap::Ctx ctx{};
        uint64_t a[8] = {47, reinterpret_cast<uint64_t>(&ch), 1};
        _exit(!kevent::kevent(ctx, 375, a).err && helpers == 1 ? 0 : 4);
      }
      if (role == 6) {
        if (kevent::kqueue_create().err) _exit(2);
        fail_starts = 1;
        kevent::watch_processes();
        // No more kevent calls or unrelated process notifications.
        for (int i = 0; i < 100 && (!proc::g_child_scans.load() || helpers < 3); ++i) sleep_ms(10);
        _exit(proc::g_child_scans.load() && helpers == 3 ? 0 : 5);
      }
      if (role == 1) proc::pid = 1;
      else if (role != 4) kevent::watch_processes();  // Child published before kqueue creation.
      if (helpers != 0) _exit(1);
      if (role == 3) kevent::reset_after_fork();
      if (kevent::kqueue_create().err) _exit(2);
      if (role == 4) kevent::watch_processes();
      _exit(helpers == (role == 3 ? 2 : 3) ? 0 : 3);
    }
    int status = 0;
    check(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
          role == 1 ? "pid 1 monitors pressure" : role == 2 ? "child before kqueue" :
          role == 3 ? "fork clears demand" : role == 4 ? "child after kqueue" :
          role == 5 ? "kevent_id starts the watcher without a kqueue fd" :
          role == 6 ? "child monitoring retries after a transient thread creation failure" :
          role == 7 ? "workqueue retains watches beyond its error batch" :
          role == 8 ? "workloop retains watches beyond its error batch" :
          role == 9 ? "in-place exec monitors the next child without reopening a queue" :
          "the surviving timer retries a failed watcher after in-place exec");
  }
  // 1. Start kevent threads with no timers, workloops, or NECP watch.
  auto kq_res = kevent::kqueue_create();
  check(kq_res.err == 0 && kq_res.v0 > 0, "kqueue_create succeeds");
  const uint64_t kq = kq_res.v0;
  check(helpers == 2, "a leaf starts only the epoll and timer threads");

  // Give helper threads time to settle into their initial waits.
  sleep_ms(150);
  const uint64_t vcs0 = total_other_thread_vcs();
  sleep_ms(2200);
  const uint64_t vcs1 = total_other_thread_vcs();
  check(vcs1 == vcs0, "idle kevent helper threads perform zero wakeups over 2.2 s");
  if (vcs1 != vcs0) printf("  observed delta vcs = %llu\n", (unsigned long long)(vcs1 - vcs0));

  // 2. Arm a one-shot 50 ms EVFILT_TIMER and confirm it wakes timer_main and fires.
  Kevent64 ch{};
  ch.ident = 42;
  ch.filter = -7;   // EVFILT_TIMER
  ch.flags = 0x11;  // EV_ADD | EV_ONESHOT
  ch.data = 50;     // 50 ms
  Kevent64 out{};
  DarwinTimespec to{1, 0};
  trap::Ctx ctx{};
  uint64_t args[8] = {kq, reinterpret_cast<uint64_t>(&ch), 1, reinterpret_cast<uint64_t>(&out), 1, 0,
                      reinterpret_cast<uint64_t>(&to), 0};
  auto ev_res = kevent::kevent(ctx, 369, args);
  check(ev_res.err == 0 && ev_res.v0 == 1 && out.ident == 42, "one-shot EVFILT_TIMER wakes sleeping timer_main");

  // A failed rearm must leave both the previous registration and its cookie intact.
  ch.flags = 0x41;  // EV_ADD | EV_RECEIPT
  ch.fflags = 0x108;  // NOTE_ABSOLUTE | NOTE_MACHTIME
  ch.data = 1;
  ch.udata = 42;
  auto receipt = kevent::kevent(ctx, 369, args);
  check(!receipt.err && receipt.v0 == 1 && out.flags == 0x4041 && !out.data, "timer receipt retains input flags");
  ch.flags = 1;
  ch.udata = 43;
  ch.fflags = 0x104;  // NOTE_MACHTIME | NOTE_NSECONDS
  uint64_t timer_only[8] = {kq, reinterpret_cast<uint64_t>(&ch), 1};
  check(kevent::kevent(ctx, 369, timer_only).err == darwin::EINVAL_, "invalid timer returns EINVAL without a list");
  Kevent64 batch[] = {ch, ch};
  batch[0].flags = 0x41;
  batch[0].filter = -10;  // EVFILT_USER, no trigger
  batch[0].fflags = 0;
  uint64_t one_receipt[8] = {kq, reinterpret_cast<uint64_t>(batch), 2, reinterpret_cast<uint64_t>(&out), 1};
  auto exhausted = kevent::kevent(ctx, 369, one_receipt);
  check(exhausted.err == darwin::EINVAL_ && out.filter == -10 && out.flags == 0x4041 && !out.data,
        "invalid timer returns EINVAL after a successful receipt fills the list");
  uint64_t collect_timer[8] = {kq, 0, 0, reinterpret_cast<uint64_t>(&out), 1, 0, reinterpret_cast<uint64_t>(&to)};
  auto original = kevent::kevent(ctx, 369, collect_timer);
  check(!original.err && original.v0 == 1 && out.udata == 42 && out.data == 1 && out.flags == 0x30,
        "invalid rearm preserves the expired absolute one-shot and its cookie");
  ch.fflags = 0;
  ch.flags = 0x11;
  ch.data = -1;
  auto due = kevent::kevent(ctx, 369, args);
  check(!due.err && due.v0 == 1 && out.ident == 42 && (out.flags & 0x4030) == 0x30 && out.data == 1,
        "negative timer fires once with EV_CLEAR");

  // Confirm helper threads return to zero wakeups once the one-shot timer has fired.
  sleep_ms(150);
  const uint64_t vcs2 = total_other_thread_vcs();
  sleep_ms(1500);
  const uint64_t vcs3 = total_other_thread_vcs();
  check(vcs3 == vcs2, "timer_main returns to zero wakeups after one-shot timer completes");
  if (vcs3 != vcs2) printf("  observed delta vcs = %llu\n", (unsigned long long)(vcs3 - vcs2));

  // 3. Verify normal workloop dispatch arms the watchdog and disarms once the workloop drains.
  KeventQos wl{};
  wl.ident = 1;
  wl.filter = -10;   // EVFILT_USER
  wl.flags = 0x11;   // EV_ADD | EV_ONESHOT
  wl.fflags = 0x01000000;  // NOTE_TRIGGER
  uint8_t list_buf[16 * 72 + 16] = {};
  uint8_t data_buf[256] = {};
  uint64_t data_left = 0;
  // Trigger event on workloop 0x1000 via kevent_id (syscall 375), then drain via workloop_collect.
  int before_req = threads::g_wl_requests.load();
  uint64_t wl_args[8] = {0x1000, reinterpret_cast<uint64_t>(&wl), 1, 0, 0, 0, 0, 0};
  auto wl_res = kevent::kevent(ctx, 375, wl_args);
  check(wl_res.err == 0 && threads::g_wl_requests.load() > before_req, "workloop event requests a worker");
  int collected = kevent::workloop_collect(0x1000, 0, 0, reinterpret_cast<uint64_t>(list_buf + 8),
                                           reinterpret_cast<uint64_t>(data_buf), sizeof data_buf,
                                           &data_left, false, 0x203);
  check(collected == 1, "workloop_collect drains the triggered event");
  int collected2 = kevent::workloop_collect(0x1000, 0, 0, reinterpret_cast<uint64_t>(list_buf + 8),
                                            reinterpret_cast<uint64_t>(data_buf), sizeof data_buf,
                                            &data_left, true, 0x203);
  check(collected2 == 0, "workloop_collect marks workloop idle on empty return");
  // Wait > 1 s for watchdog pass to observe idle workloop and disarm, then verify 0 wakeups.
  sleep_ms(1300);
  const uint64_t vcs4 = total_other_thread_vcs();
  sleep_ms(1500);
  const uint64_t vcs5 = total_other_thread_vcs();
  check(vcs5 == vcs4, "watchdog disarms after workloop becomes idle");
  if (vcs5 != vcs4) printf("  observed delta vcs = %llu\n", (unsigned long long)(vcs5 - vcs4));

  // 4. Verify NECP route watch wakes timer_main for periodic tick and stops when cleared.
  int ticks0 = trap::g_necp_ticks.load();
  trap::g_necp_watch.store(true, std::memory_order_release);
  kevent::watch_network(-1);
  sleep_ms(3300);
  int ticks1 = trap::g_necp_ticks.load();
  check(ticks1 > ticks0, "NECP route watch still ticks when active");
  trap::g_necp_watch.store(false, std::memory_order_release);
  sleep_ms(3200);
  int ticks2 = trap::g_necp_ticks.load();
  check(ticks2 == ticks1, "NECP route tick stops once route watch clears");

  // 5. A leaf process ignores foreign process events until the first EVFILT_PROC.
  shm::wake_all(&proc::g_proc_events);
  sleep_ms(50);
  check(proc::g_child_scans.load() == 0, "foreign process event does not wake an unused process watcher");
  Kevent64 watch{}, event{};
  watch.ident = 101;
  watch.filter = -5;          // EVFILT_PROC
  watch.flags = 0x41;         // EV_ADD | EV_RECEIPT
  watch.fflags = 0x20000000;  // NOTE_EXEC
  uint64_t proc_args[8] = {kq, reinterpret_cast<uint64_t>(&watch), 1, reinterpret_cast<uint64_t>(&event), 1, 0,
                           reinterpret_cast<uint64_t>(&to), 0};
  watch.ident = 102;  // Missing target.
  auto missing = kevent::kevent(ctx, 369, proc_args);
  check(!missing.err && missing.v0 == 1 && event.data == darwin::ESRCH_ && helpers == 2,
        "an invalid target does not start a watcher");
  watch.ident = 101;
  watch.flags = 1;  // EV_ADD with no receipt or output buffer.
  uint64_t no_out[8] = {kq, reinterpret_cast<uint64_t>(&watch), 1};
  fail_starts = 1;
  auto silent = kevent::kevent(ctx, 369, no_out);
  check(silent.err == darwin::EAGAIN_ && helpers == 2,
        "a failed process watch without an output slot returns EAGAIN");
  KeventQos changes[2]{}, results[16]{};
  changes[0].ident = 84;
  changes[0].filter = -7;  // EVFILT_TIMER
  changes[0].flags = 1;
  changes[0].fflags = 3;   // NOTE_SECONDS | NOTE_USECONDS
  changes[1] = changes[0];
  changes[1].ident = 85;
  uint64_t failed_timers[8] = {48, reinterpret_cast<uint64_t>(changes), 2, reinterpret_cast<uint64_t>(results), 1};
  auto exhausted_id = kevent::kevent(ctx, 375, failed_timers);
  check(exhausted_id.err == darwin::EINVAL_ && results[0].ident == 84 && results[0].data == darwin::EINVAL_,
        "kevent_id reports invalid timer after an error fills the list");
  int rejected = kevent::workq_collect(reinterpret_cast<uint64_t>(changes), 2,
                                       reinterpret_cast<uint64_t>(results), reinterpret_cast<uint64_t>(data_buf),
                                       sizeof data_buf, &data_left, false);
  check(rejected == 2 && results[0].ident == 84 && results[1].ident == 85 &&
            results[0].flags == 0x4001 && results[1].flags == 0x4001 &&
            results[0].data == darwin::EINVAL_ && results[1].data == darwin::EINVAL_ && data_left == sizeof data_buf,
        "workqueue reports both invalid timers as EV_ERROR");
  changes[0] = {};
  changes[0].ident = 102;  // ESRCH takes the only output slot.
  changes[0].filter = -5;
  changes[0].flags = 1;
  changes[1] = changes[0];
  changes[1].ident = 101;
  uint64_t one_slot[8] = {48, reinterpret_cast<uint64_t>(changes), 2, reinterpret_cast<uint64_t>(results), 1};
  fail_starts = 1;
  auto full = kevent::kevent(ctx, 375, one_slot);
  check(full.err == darwin::EAGAIN_ && results[0].data == darwin::ESRCH_ && helpers == 2,
        "kevent_id reports failed watcher startup even after a previous error fills the list");
  fail_starts = 1;
  bool pending = true;
  int count = kevent::workq_collect(reinterpret_cast<uint64_t>(&changes[1]), 1,
                                    reinterpret_cast<uint64_t>(results), reinterpret_cast<uint64_t>(data_buf),
                                    sizeof data_buf, &data_left, false, &pending);
  check(count == 1 && results[0].ident == 101 && (results[0].flags & 0x4000) &&
            results[0].data == darwin::EAGAIN_ && !pending && data_left == sizeof data_buf && helpers == 2,
        "workqueue returns a failed watch as EV_ERROR and consumes no stack data");
  watch.flags = 0x41;
  fail_starts = 1;
  auto failed = kevent::kevent(ctx, 369, proc_args);
  check(!failed.err && failed.v0 == 1 && event.flags == (watch.flags | 0x4000) && event.data == darwin::EAGAIN_,
        "watcher startup failure is reported to the caller");
  auto added = kevent::kevent(ctx, 369, proc_args);
  check(!added.err && added.v0 == 1 && event.flags == (watch.flags | 0x4000) && !event.data, "EVFILT_PROC registered");
  // Send immediately: the watcher may not have entered its first scan.
  ++proc::g_execs;
  shm::wake_all(&proc::g_proc_events);
  proc_args[1] = proc_args[2] = 0;
  auto note = kevent::kevent(ctx, 369, proc_args);
  check(!note.err && note.v0 == 1 && event.ident == watch.ident && event.fflags == watch.fflags &&
            !(event.flags & 0x4000),
        "first EVFILT_PROC delivers NOTE_EXEC");
  kevent::watch_processes();
  check(helpers == 3, "a child and EVFILT_PROC use one watcher");
  tcp_rearm(kq);

  return failures ? 1 : 0;
}
