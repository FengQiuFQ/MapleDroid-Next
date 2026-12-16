// SPDX-License-Identifier: GPL-3.0-or-later
// Keep the real event lock from collect through the next registration. This
// needs the private operations, not a test hook in the production kernel.
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>

#include "../../kernel/kevent.cpp"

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
bool event_state(int32_t, uint32_t* execs, uint32_t* forks, bool*, int32_t*) {
  // No valid counter result when the target has been reaped.
  *execs = *forks = 0;
  return false;
}
}  // namespace proc
namespace threads {
void workloop_request(uint64_t, int32_t) {}
void kevent_request(bool) {}
}
namespace ipc {
static std::atomic<uint64_t> installing{0};
static uint64_t cleared;
void set_ready_batch_hook(ReadyBatchHook) {}
uint64_t set_ready_hook(uint32_t name, ReadyHook ready, uint64_t cookie, const std::atomic<uint64_t>*) {
  if (name == 99) {
    installing.store(cookie);
    while (installing.load()) std::this_thread::yield();
    return 99;
  }
  ready(cookie);
  return 1;
}
void clear_ready_hook(uint32_t, uint64_t cookie) { cleared = cookie; }
bool rearm_ready_hook(uint32_t, uint64_t, uint64_t, const std::atomic<uint64_t>&) { return false; }
uint64_t receive_into(uint32_t, uint64_t, uint64_t, uint32_t, uint32_t*, uint32_t*, bool*, uint64_t) {
  std::abort();
}

bool peek(uint32_t name, uint32_t*, uint32_t* member, uint64_t key) {
  if (key != 1) std::abort();
  // produce has marked the original busy and released the lock. Don't
  // finish delivery until EV_DELETE has bound itself to that registration.
  for (;;) {
    {
      kevent::KevHold hold;
      if (kevent::g_busy_waiters) break;
    }
    std::this_thread::yield();
  }
  *member = name;
  return true;
}
}  // namespace ipc

namespace kevent {
// Exclude the first slot, which owns an edge fd. Other knote pages should
// stay shared until the child actually uses them.
bool fork_knote_pages() {
  constexpr int count = 1024, slot = count / 2;
  const int edge = eventfd(0, EFD_CLOEXEC);
  const int q = workq_kq();
  if (edge < 0 || q < 0) std::abort();
  for (int i = 0; i < count; ++i) {
    if (free_knote() != i) std::abort();
    attach_knote(i, q);
    g_knotes[i].kev.filter = EVFILT_USER;
  }
  g_knotes[0].edge_fd = edge;
  g_knotes[slot].kev.filter = EVFILT_MACHPORT;
  const uint64_t cookie = (++g_mach_generation << 16) | (slot + 1);
  g_mach_cookie[slot].store(cookie);
  const auto page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  const auto lo = (reinterpret_cast<uintptr_t>(g_knotes + 1) + page - 1) / page * page;
  const auto hi = reinterpret_cast<uintptr_t>(g_knotes + count) / page * page;
  if (lo >= hi) std::abort();
  pid_t child = fork();
  if (child < 0) std::abort();
  if (!child) {
    if (mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ)) _exit(1);
    reset_after_fork();
    if (g_knote_end || fcntl(edge, F_GETFD) != -1 || errno != EBADF) _exit(2);
    port_ready(cookie);  // A late callback must ignore the inherited slot.
    // Reuse the closed number, then snapshot a reservation before attachment.
    const int fd = eventfd(0, EFD_CLOEXEC);
    if (fd < 0 || (fd != edge && dup2(fd, edge) != edge) || free_knote() != 0) _exit(9);
    reset_after_fork();
    if (fcntl(edge, F_GETFD) < 0) _exit(10);
    if (mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE)) _exit(3);
    const int fresh = workq_kq();
    if (fresh < 0 || g_kqs[fresh].knote_head) _exit(4);
    for (int i = 0; i <= slot; ++i) {
      if (free_knote() != i) _exit(5);
      attach_knote(i, fresh);
      const Knote& k = g_knotes[i];
      if (k.edge_fd != -1 || k.timer_pos != -1 || k.active || k.kev.filter) _exit(6);
    }
    auto& reused = g_knotes[slot];
    reused.kev.filter = EVFILT_MACHPORT;
    const uint64_t next = (++g_mach_generation << 16) | (slot + 1);
    g_mach_cookie[slot].store(next);
    port_ready(cookie);
    if (reused.active) _exit(7);
    port_ready(next);
    _exit(reused.active ? 0 : 8);
  }
  int status;
  if (waitpid(child, &status, 0) != child) std::abort();
  bool ok = WIFEXITED(status) && !WEXITSTATUS(status) && fcntl(edge, F_GETFD) >= 0 &&
            g_knote_end == count && g_knotes[slot].used;
  reset_after_fork(false);
  ok = ok && !g_knotes[slot].used && fcntl(edge, F_GETFD) == -1 && errno == EBADF;
  printf("fork reset: %zu read-only knote pages, fd reuse, status %d: %s\n",
         static_cast<size_t>((hi - lo) / page), status, ok ? "ok" : "FAIL");
  return ok;
}

bool reaped_process() {
  KevHold hold;
  int q = workq_kq(), i = free_knote();
  if (q < 0 || i < 0) std::abort();
  Knote& k = g_knotes[i];
  attach_knote(i, q);
  k.kev.filter = EVFILT_PROC;
  k.kev.fflags = NOTE_EXIT | NOTE_EXITSTATUS | NOTE_EXEC | NOTE_FORK;
  k.enabled = true;
  k.p_execs = 2;
  k.p_forks = 3;
  k.p_status = 7 << 8;
  proc_check(i);
  Kev ev{};
  bool ok = k.p_execs == 2 && k.p_forks == 3;
  int n = collect(q, &ev, 1, nullptr, 0, false);
  ok = ok && n == 1 && ev.fflags == NOTE_EXIT && ev.data == (7 << 8) && !k.used;
  printf("reaped watch reports only exit: %s\n", ok ? "ok" : "FAIL");
  return ok;
}

// A retired close may outlive exec. Stop EV_ADD at the descriptor barrier,
// reset the table, and check both an empty slot and a new queue in that slot.
bool exec_watch(bool reuse) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) std::abort();
  int slot = workq_kq();
  std::thread registrar;
  bool pending = true;
  int count = -1;
  {
    FdChange closing(-1, pair[0]);
    if (fd_closed(pair[0])) std::abort();
    closing.retired();
    registrar = std::thread([&] {
      Kev changes[2]{}, events[16]{};
      changes[0].ident = pair[0];
      changes[0].filter = EVFILT_READ;
      changes[0].flags = EV_ADD;
      // The rest of an old changelist must not land in the new image.
      changes[1].ident = 7;
      changes[1].filter = EVFILT_USER;
      changes[1].flags = EV_ADD;
      uint64_t left;
      count = workq_collect(reinterpret_cast<uint64_t>(changes), 2, reinterpret_cast<uint64_t>(events),
                            0, 0, &left, false, &pending);
    });
    for (int attempt = 0; ; ++attempt) {
      {
        Hold h(g_fd_change);
        if (g_fd_waiting) break;
      }
      if (attempt == 5000) std::abort();
      usleep(1000);
    }
    reset_after_fork(false);
    KevHold h;
    if (reuse && workq_kq() != slot) std::abort();
    close(pair[0]);
  }
  registrar.join();
  close(pair[1]);
  auto& q = g_kqs[slot];
  bool ok = !count && !pending && q.used == reuse && !q.active_refs && !q.knote_head;
  printf("exec watch reuse=%d refs=%u watches=%u: %s\n", reuse, q.active_refs, q.knote_head, ok ? "ok" : "FAIL");
  return ok;
}

// Stop a registrar and its deleter across in-place exec. Leave the new
// registration busy to check both stores made by the old registrar.
bool exec_mach_watch() {
  reset_after_fork(false);
  const int q = workq_kq();
  Kev add{};
  add.ident = 99;
  add.filter = EVFILT_MACHPORT;
  add.flags = EV_ADD;
  int added = 0, deleted = 0;
  std::thread registrar([&] {
    KevHold h;
    added = apply(q, add);
  });
  while (!ipc::installing.load()) std::this_thread::yield();
  const uint64_t cookie = ipc::installing.load();
  std::thread deleter([&] {
    Kev del = add;
    del.flags = EV_DELETE;
    KevHold h;
    deleted = apply(q, del);
  });
  for (;;) {
    {
      KevHold h;
      if (g_busy_waiters) break;
    }
    std::this_thread::yield();
  }
  reset_after_fork(false);
  deleter.join();
  {
    KevHold h;
    Kev next = add;
    next.ident = 100;
    if (workq_kq() != q || apply(q, next) || g_kqs[q].knote_head != 1) std::abort();
    g_knotes[0].busy = true;
  }
  ipc::installing.store(0);
  registrar.join();
  bool ok = added == d::EBADF_ && deleted == d::EBADF_ && ipc::cleared == cookie &&
            !g_busy_waiters && g_knotes[0].watch_key == 1 && g_knotes[0].busy;
  reset_after_fork(false);
  printf("exec Mach registration preserves reused slot and wakes delete: %s\n", ok ? "ok" : "FAIL");
  return ok;
}

bool busy_delete(bool reuse, bool specific) {
  Kev old{};
  old.ident = 51;
  old.filter = EVFILT_MACHPORT;
  old.flags = EV_ADD | EV_UDATA_SPECIFIC | (reuse ? EV_ONESHOT : 0);
  old.udata = 11;
  Kev next = old;
  next.flags = EV_ADD | EV_UDATA_SPECIFIC;
  if (!reuse) next.udata = 22;

  int kq, slot, result = -1;
  std::thread waiter;
  {
    KevHold hold;
    kq = workq_kq();
    if (apply(kq, old)) std::abort();
    slot = find(kq, old.ident, old.filter, old.udata, true);
    waiter = std::thread([&] {
      Kev del = old;
      del.flags = EV_DELETE | (specific ? EV_UDATA_SPECIFIC : 0);
      KevHold lock;
      result = apply(kq, del);
    });

    Kev event{};
    if (collect(kq, &event, 1, nullptr, 0, false) != 1 || event.udata != old.udata) std::abort();
    // Install the new head (or reuse the one-shot slot with identical
    // udata) before apply releases the lock to publish its ready hook.
    if (apply(kq, next)) std::abort();
  }
  waiter.join();

  KevHold hold;
  int survivor = find(kq, next.ident, next.filter, next.udata, true);
  bool ok = !result && slot >= 0 && survivor >= 0 && (survivor == slot) == reuse;
  if (!reuse && find(kq, old.ident, old.filter, old.udata, true) >= 0) ok = false;
  while (g_kqs[kq].knote_head) drop(g_kqs[kq].knote_head - 1);
  printf("Mach EV_DELETE %s specific=%d: %s\n", reuse ? "reuse" : "prepend", specific, ok ? "ok" : "FAIL");
  return ok;
}
}  // namespace kevent
}  // namespace idroid

int main() {
  alarm(10);
  bool ok = idroid::kevent::fork_knote_pages();
  ok &= idroid::kevent::reaped_process();
  for (bool reuse : {false, true})
    for (bool specific : {false, true}) ok &= idroid::kevent::busy_delete(reuse, specific);
  for (bool reuse : {false, true}) ok &= idroid::kevent::exec_watch(reuse);
  ok &= idroid::kevent::exec_mach_watch();
  return ok ? 0 : 1;
}
