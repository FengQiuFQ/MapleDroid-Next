// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of Mach thread_info (MIG_thread_info = 3612, kernel/mig.cpp + kernel/signals.cpp):
// verifies THREAD_BASIC_INFO (3), THREAD_IDENTIFIER_INFO (4), and THREAD_EXTENDED_INFO (5)
// on both the calling thread (RUSAGE_THREAD fast path) and a peer thread (/proc/self/task/<tid>),
// plus short-buffer, unknown-flavor, retired-thread, and invalid-kobject error handling.
//   scripts/test-host.sh
#include <pthread.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/ipc.h"
#include "../../kernel/iokit.h"
#include "../../kernel/memobj.h"
#include "../../kernel/mig.h"
#include "../../kernel/proc.h"
#include "../../kernel/signals.h"
#include "../../kernel/threads.h"
#include "../../kernel/vm.h"

namespace idroid {

uint32_t g_log_mask = 0;
char g_exe_path[1024] = "threadinfotest";

namespace threads {
Registration g_reg{};
}  // namespace threads

void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}

[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}

// Stubs for unused subsystems referenced by other switch arms in mig.cpp / signals.cpp.
namespace vm {
int map_anon(uint64_t*, uint64_t, uint64_t, uint32_t, int) { return 1; }
int protect(uint64_t, uint64_t, int) { return 0; }
int deallocate(uint64_t, uint64_t) { return 0; }
bool write_held(uint64_t) { return false; }
uint64_t mapped_bytes() { return 0; }
int reclaim_allocate(uint32_t, uint32_t, uint64_t*, uint64_t*) { return 4; }
int reclaim_flush(uint32_t, uint64_t*, uint64_t*) { return 4; }
int reclaim_resize(uint32_t, uint64_t*, uint64_t*) { return 4; }
}  // namespace vm

namespace ipc {
int current_task() { return 0; }
int32_t pid_of_task(int) { return getpid(); }
uint32_t task_port_name(int, int32_t) { return 0; }
int host_special_get(int, uint32_t*) { return 4; }
int host_special_set(int, uint32_t) { return 0; }
int special_port_get(int, int, uint32_t*) { return 4; }
int special_port_set(int, int, uint32_t) { return 0; }
uint32_t semaphore_create(int32_t) { return 0; }
uint64_t semaphore_destroy(uint32_t) { return 0; }
void eventlink_create(uint32_t[2]) {}
uint64_t eventlink_destroy(uint32_t) { return 0; }
uint64_t eventlink_associate(uint32_t, uint8_t) { return 0; }
int registered_get(int, int, uint32_t*) { return 4; }
int registered_set(int, int, uint32_t) { return 0; }
int port_deallocate(uint32_t) { return 0; }
static int port_destroy_calls = 0;
static int port_destroy_task = -1;
static uint32_t port_destroy_name = 0;
static int32_t port_destroy_pid = -1;
static int port_destroy_rc = 0;
int port_destroy(int task, uint32_t name, int32_t expected_pid) {
  ++port_destroy_calls;
  port_destroy_task = task;
  port_destroy_name = name;
  port_destroy_pid = expected_pid;
  return port_destroy_rc;
}
int port_get_refs(int, uint32_t, uint32_t, uint32_t*) { return 4; }
int port_get_context(uint32_t, uint64_t*) { return 4; }
int port_set_context(uint32_t, uint64_t) { return 0; }
// bsdthread_create has published this port, but the worker hasn't registered yet.
constexpr uint32_t kStartingPort = 0x5203;
mig::Kobj kobject_of(uint32_t port, uint64_t* data) {
  if (port == 0x103 || port == 0x203) {
    if (data) *data = port == 0x103 ? 0 : 1;
    return mig::Kobj::kTask;
  }
  return port == kStartingPort ? mig::Kobj::kThread : mig::Kobj::kNone;
}
uint32_t kobject_port(mig::Kobj, uint64_t) { return 0; }
static uint32_t owned_thread;
uint64_t kobject_key(uint32_t name, mig::Kobj kind) {
  return name && name == owned_thread && kind == mig::Kobj::kThread ? 1 : 0;
}
void processor_set_counts(uint32_t& tasks, uint32_t& threads) { tasks = 1; threads = 1; }
bool port_space_basic_info(int, uint32_t& table_size, uint32_t& inuse) { table_size = 0; inuse = 0; return false; }
bool get_reclaim_buffer(int, uint64_t*, uint64_t*) { return false; }
}  // namespace ipc

namespace proc {
int32_t self_pid() { return getpid(); }
void stay_if_ending() {}
int32_t asid_of_pid(int32_t) { return 100000; }
bool cred_of_pid(int32_t pid, Cred* out) {
  if (pid != getpid()) return false;
  out->euid = 501;
  out->egid = 20;
  return true;
}
bool dyld_info_of_pid(int32_t, uint64_t*, uint64_t*) { return false; }
Cred& cred() { static Cred c{}; return c; }
int32_t host_pid_of(int32_t p) { return p == getpid() ? getpid() : -1; }
int task_of_pid(int32_t) { return -1; }
static MemoryPressure pressure{80, false};
static int host_reads;
static constexpr uint64_t kFreeBytes = 4096;
MemoryPressure memory_pressure() { return pressure; }
bool host_mem_available_bytes(uint64_t* out) {
  ++host_reads;
  *out = kFreeBytes;
  return true;
}
int task_suspend_resume(int, bool) { return 0; }
bool crash_report(int, int, uint64_t, uint64_t, uint64_t, uint64_t) { return false; }
int darwin_signal_to_linux(int s) { return s; }
void note_exit(int) {}
}  // namespace proc

namespace memobj {
int make_entry(uint64_t*, uint64_t, uint32_t, uint32_t, uint32_t*) { return 4; }
int map_entry(uint64_t, uint64_t*, uint64_t, uint64_t, uint32_t, uint64_t, bool, int) { return 4; }
int map_entry_remote(int, uint64_t, uint64_t*, uint64_t, uint64_t, uint32_t, uint64_t, bool, int) { return 4; }
int remap_remote(int, uint64_t*, uint64_t, uint64_t, uint32_t, uint64_t, bool, int*, int*) { return 4; }
static int remap_calls;
int remap(uint64_t*, uint64_t, uint64_t, uint32_t, uint64_t, bool, int*, int*) {
  ++remap_calls;
  return 0;
}
int vm_copy(uint64_t, uint64_t, uint64_t) { return 4; }
Ledger ledger_of(uint64_t) { return Ledger::kNone; }
int logical_prot(uint64_t, int p) { return p; }
bool cow_fault(uint64_t) { return false; }
bool prepare_write(uint64_t, uint64_t) { return false; }
static uint64_t write_base;
bool region(uint64_t addr, Region* out) {
  if (!write_base || addr < write_base || addr >= write_base + 0x4000) return false;
  *out = {write_base, write_base + 0x4000, 0, PROT_READ | PROT_WRITE, false};
  return true;
}
}  // namespace memobj

namespace identity {
bool ios() { return true; }
}  // namespace identity

namespace iokit {
static int direct_count;
// Exercise the real MIG writer with both the legacy and the direct IOKit path.
bool serve(mig::Kobj, const mig::Request& rq, mig::ReplySpec& out) {
  if (rq.id != 2865 && rq.id != 2866) return false;
  const uint8_t bytes[] = {9, 0, 1};
  const uint64_t scalar = 0x1122334455667788ull;
  if (rq.remote == 1) {
    out.inband(bytes, sizeof bytes);
    out.u32(1);
    out.u64(scalar);
    out.u64(0);
  } else {
    out.method_output(bytes, sizeof bytes, &scalar, 1, 0);
    if (out.method.written) ++direct_count;
  }
  return true;
}
}  // namespace iokit

namespace kevent {
void dump_state() {}
}  // namespace kevent

namespace trap {
void dispatch(Ctx&, int) {}
void task_counters(int, uint8_t (&)[96], bool) {}
bool copy_out(uint64_t dst, const void* src, size_t n) {
  if (!vm::range_in_guest(dst, n)) return false;
  iovec local{const_cast<void*>(src), n}, remote{reinterpret_cast<void*>(dst), n};
  return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}
int translate_signal(int s) { return s; }
bool deliver_signal(int, const siginfo_t*, ucontext_t*) { return false; }
int32_t audit_auid_of(int32_t) { return -1; }
bool entitlement(const char*, const char*, char*, size_t) { return false; }
}  // namespace trap

namespace loader {
struct CrashInfo { uint64_t addr; const char* name; };
int crash_infos(CrashInfo*, int) { return 0; }
bool image_at(uint64_t, char*, size_t, uint64_t*) { return false; }
}  // namespace loader

namespace isa {
bool emulate(ucontext_t*, uint32_t) { return false; }
}  // namespace isa

namespace isa_compat {
void note_copy(uint64_t, uint64_t, uint64_t) {}
}  // namespace isa_compat

namespace commpage {
uint64_t absolute_time() { return 0; }
}  // namespace commpage

}  // namespace idroid

using namespace idroid;

static int failures = 0;

static void check(bool ok, const char* what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok   %s\n", what);
  }
}

static constexpr uint32_t kMigThreadInfo = 3612;
static constexpr int32_t kKernSuccess = 0;
static constexpr int32_t kKernInvalidArgument = 4;
static constexpr int32_t kKernFailure = 5;

struct ReplyView {
  uint32_t id = 0;
  int32_t ret = -1;
  uint32_t count = 0;
  uint32_t words[128] = {};
};

static bool call_thread_info(uint32_t port, mig::Kobj kind, int32_t flavor, uint32_t count,
                             uint32_t payload_bytes, ReplyView* out, uint32_t id = kMigThreadInfo) {
  uint8_t body[16] = {};
  static const uint8_t kNdr[8] = {0, 0, 0, 0, 1, 0, 0, 0};
  memcpy(body, kNdr, 8);
  memcpy(body + 8, &flavor, 4);
  memcpy(body + 12, &count, 4);

  mig::Request rq{};
  rq.size = 24 + 8 + payload_bytes;
  rq.remote = port;
  rq.local = 0x2003;
  rq.id = id;
  rq.body = body;
  if (!mig::parse(rq)) return false;

  trap::Ctx ctx{};
  uint8_t reply[1024] = {};
  uint32_t rsize = 0;
  uint64_t notifier = 0;
  mig::serve(ctx, kind, rq, reply, sizeof reply, &rsize, &notifier);
  if (rsize < 36) return false;
  memcpy(&out->id, reply + 20, 4);
  memcpy(&out->ret, reply + 32, 4);
  if (out->ret == kKernSuccess) {
    if (rsize < 40) return false;
    memcpy(&out->count, reply + 36, 4);
    if (out->count > 128 || rsize < 40 + 4 * out->count) return false;
    memcpy(out->words, reply + 40, 4 * out->count);
  }
  return true;
}

struct PeerState {
  static constexpr uint32_t kPort = 0x5103;
  static constexpr uint64_t kTsd = 0x16f056780ull;
  std::atomic<bool> ready{false};
  std::atomic<bool> stop{false};
  std::atomic<ThreadHost*> th{nullptr};
  std::atomic<int32_t> tid{0};
};

static void* peer_main(void* arg) {
  auto* p = static_cast<PeerState*>(arg);
  prctl(PR_SET_NAME, "peer ) worker", 0, 0, 0);
  ThreadHost* th = thread_prepare();
  th->tsd = PeerState::kTsd;
  __atomic_store_n(&th->thread_port, PeerState::kPort, __ATOMIC_RELEASE);
  p->tid.store(th->host_tid, std::memory_order_release);
  p->th.store(th, std::memory_order_release);
  p->ready.store(true, std::memory_order_release);
  while (!p->stop.load(std::memory_order_acquire)) usleep(1000);
  thread_retire();
  return nullptr;
}

static void check_method_replies() {
  for (uint32_t id : {2865u, 2866u}) {
    for (unsigned cap = 0; cap <= 80; ++cap) {
      uint8_t reply[2][80];
      memset(reply, 0xa5, sizeof reply);
      uint32_t sizes[2]{};
      iokit::direct_count = 0;
      for (int i = 0; i < 2; ++i) {
        mig::Request rq{};
        rq.id = id;
        rq.local = 0x2003;
        rq.remote = i + 1;
        trap::Ctx ctx{};
        uint64_t notifier = 0;
        mig::serve(ctx, mig::Kobj::kIoConnect, rq, reply[i], cap, &sizes[i], &notifier);
      }
      if (sizes[0] != 64 || sizes[1] != sizes[0] || memcmp(reply[0], reply[1], 80) ||
          iokit::direct_count != (cap >= 64)) {
        check(false, "IOConnect reply and trailer");
        return;
      }
    }
  }
  check(true, "IOConnect reply and trailer");
}

// Both os_proc_available_memory and TASK_VM_INFO use the same RSS budget.
// A missing MemAvailable must not publish zero or skip the host cap.
static void check_budget(long available, int expected_level, bool capped) {
  proc::pressure = proc::pressure.sample(10000, available);
  check(proc::memorystatus_level() == expected_level, "guest pressure reading");
  proc::host_reads = 0;
  const uint64_t self = mig::self_limit_bytes_remaining();
  check(capped ? self == proc::kFreeBytes : self > proc::kFreeBytes, "self memory budget");
  check(proc::host_reads == (capped ? 1 : 0), "self fallback count");

  ReplyView reply{};
  proc::host_reads = 0;
  constexpr uint32_t kTaskPort = 0x4003, kTaskInfo = 3405;
  check(call_thread_info(kTaskPort, mig::Kobj::kTask, 22, 93, 8, &reply, kTaskInfo) &&
            reply.id == kTaskInfo + 100 && reply.ret == kKernSuccess && reply.count == 93,
        "TASK_VM_INFO reply");
  uint64_t remaining = 0;
  memcpy(&remaining, reply.words + 336 / 4, sizeof remaining);
  check(capped ? remaining == proc::kFreeBytes : remaining > proc::kFreeBytes, "task memory budget");
  check(proc::host_reads == (capped ? 1 : 0), "task fallback count");
}

int main() {
  check_method_replies();
  constexpr uint32_t kSelfPort = 0x5003;
  constexpr uint64_t kSelfTsd = 0x16f012340ull;
  prctl(PR_SET_NAME, "twoyi-test", 0, 0, 0);
  ThreadHost* self = thread_prepare();
  self->tsd = kSelfTsd;
  __atomic_store_n(&self->thread_port, kSelfPort, __ATOMIC_RELEASE);

  check_budget(6000, 60, false);
  check_budget(-1, 60, true);  // MemTotal only
  check_budget(-1, 60, true);
  check_budget(2500, 25, false);
  check_budget(2499, 24, true);
  check_budget(7000, 70, false);

  // 1. Self THREAD_BASIC_INFO (flavor 3, count 10), including larger input count.
  ReplyView r1{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 3, 10, 8, &r1), "self basic reply parsed");
  check(r1.id == kMigThreadInfo + 100, "self basic reply id");
  check(r1.ret == kKernSuccess && r1.count == 10, "self basic KERN_SUCCESS count 10");
  int32_t b1[10];
  memcpy(b1, r1.words, sizeof b1);
  check(b1[0] >= 0 && b1[1] >= 0 && b1[1] < 1000000, "self basic user_time range");
  check(b1[2] >= 0 && b1[3] >= 0 && b1[3] < 1000000, "self basic system_time range");
  check(b1[5] == 1 && b1[6] == 1 && b1[8] == 0, "self basic policy=TIMESHARE state=RUNNING susp=0");

  // Burn some user CPU and verify CPU sample stays valid and monotonic.
  volatile uint64_t sink = 0;
  for (uint64_t i = 0; i < 2000000; ++i) sink = sink + i;
  (void)sink;

  ReplyView r2{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 3, 32, 8, &r2), "self basic oversized count parsed");
  check(r2.ret == kKernSuccess && r2.count == 10, "self basic oversized count clamped to 10");
  int32_t b2[10];
  memcpy(b2, r2.words, sizeof b2);
  uint64_t t1 = static_cast<uint64_t>(b1[0]) * 1000000ull + static_cast<uint64_t>(b1[1]) +
                static_cast<uint64_t>(b1[2]) * 1000000ull + static_cast<uint64_t>(b1[3]);
  uint64_t t2 = static_cast<uint64_t>(b2[0]) * 1000000ull + static_cast<uint64_t>(b2[1]) +
                static_cast<uint64_t>(b2[2]) * 1000000ull + static_cast<uint64_t>(b2[3]);
  check(t2 >= t1, "self basic CPU time monotonic");

  // 2. Self THREAD_IDENTIFIER_INFO (flavor 4, count 6; oversized count preserved like XNU).
  ReplyView rid{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 6, 8, &rid), "self identifier parsed");
  check(rid.ret == kKernSuccess && rid.count == 6, "self identifier KERN_SUCCESS count 6");
  uint64_t ids[3];
  memcpy(ids, rid.words, sizeof ids);
  check(ids[0] == static_cast<uint64_t>(gettid()), "self identifier thread_id == host tid");
  check(ids[1] == kSelfTsd && ids[2] == 0, "self identifier thread_handle == tsd");

  ReplyView rid_big{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 32, 8, &rid_big),
        "self identifier oversized parsed");
  check(rid_big.ret == kKernSuccess && rid_big.count == 32,
        "self identifier oversized count preserved (matches XNU)");
  uint32_t padding[26] = {};
  check(memcmp(rid_big.words + 6, padding, sizeof padding) == 0, "identifier oversized tail zero");

  threads::g_reg.dispatch_queue_offset = 0x20;
  ReplyView queue{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, UINT32_MAX, 8, &queue) &&
            queue.ret == kKernSuccess && queue.count == 32,
        "identifier count capped at THREAD_INFO_MAX");
  memcpy(ids, queue.words, sizeof ids);
  check(ids[2] == kSelfTsd + 0x20, "identifier dispatch_qaddr points to the TSD slot");

  // 3. Self THREAD_EXTENDED_INFO (flavor 5, count 28).
  ReplyView rext{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 5, 28, 8, &rext), "self extended parsed");
  check(rext.ret == kKernSuccess && rext.count == 28, "self extended KERN_SUCCESS count 28");
  const uint8_t* eb = reinterpret_cast<const uint8_t*>(rext.words);
  uint64_t ext_ns[2];
  memcpy(ext_ns, eb, sizeof ext_ns);
  check(ext_ns[0] + ext_ns[1] >= t2 * 1000ull, "self extended CPU time in nanoseconds >= basic");
  int32_t ext_meta[8];
  memcpy(ext_meta, eb + 16, sizeof ext_meta);
  check(ext_meta[1] == 1 && ext_meta[2] == 1 && ext_meta[5] == 31 && ext_meta[7] == 63,
        "self extended policy/state/pri");
  check(strcmp(reinterpret_cast<const char*>(eb + 48), "twoyi-test") == 0, "self extended name");

  // 4. Peer thread (/proc/self/task/<tid>/stat + comm + suspended state + retired).
  PeerState peer{};
  pthread_t pt{};
  int prc = create_host_thread(&pt, nullptr, peer_main, &peer);
  check(prc == 0, "peer thread created");
  if (prc != 0) fatal("create_host_thread failed: %d", prc);
  while (!peer.ready.load(std::memory_order_acquire)) usleep(500);

  ReplyView pb{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 3, 10, 8, &pb), "peer basic parsed");
  check(pb.ret == kKernSuccess && pb.count == 10, "peer basic KERN_SUCCESS count 10");
  int32_t pbi[10];
  memcpy(pbi, pb.words, sizeof pbi);
  check(pbi[0] >= 0 && pbi[1] >= 0 && pbi[1] < 1000000 && pbi[2] >= 0 && pbi[3] >= 0 && pbi[3] < 1000000,
        "peer basic CPU time range");
  check(pbi[5] == 1 && (pbi[6] == 1 || pbi[6] == 3) && pbi[8] == 0, "peer basic running/waiting");

  const uint32_t timeshare[] = {63, 31, 31, 0, 0};
  ReplyView sched{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 10, 5, 8, &sched) &&
        sched.ret == kKernInvalidArgument, "timeshare requires a live local send right");
  ipc::owned_thread = PeerState::kPort;
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 10, 32, 8, &sched) &&
        sched.ret == kKernSuccess && sched.count == 5 && memcmp(sched.words, timeshare, sizeof timeshare) == 0,
        "peer timeshare defaults");
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 10, 4, 8, &sched) &&
        sched.ret == kKernInvalidArgument, "timeshare short count rejected");

  ReplyView pidr{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 4, 6, 8, &pidr), "peer identifier parsed");
  check(pidr.ret == kKernSuccess && pidr.count == 6, "peer identifier KERN_SUCCESS count 6");
  uint64_t pids[3];
  memcpy(pids, pidr.words, sizeof pids);
  check(pids[0] == static_cast<uint64_t>(peer.tid.load()) && pids[1] == PeerState::kTsd,
        "peer identifier matches tid/tsd");
  check(pids[2] == PeerState::kTsd + 0x20, "peer dispatch_qaddr uses the peer's TSD");

  ReplyView pext{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 5, 28, 8, &pext), "peer extended parsed");
  check(pext.ret == kKernSuccess && pext.count == 28, "peer extended KERN_SUCCESS count 28");
  uint64_t pext_ns[2];
  memcpy(pext_ns, pext.words, sizeof pext_ns);
  uint64_t pt1 = static_cast<uint64_t>(pbi[0]) * 1000000ull + static_cast<uint64_t>(pbi[1]) +
                 static_cast<uint64_t>(pbi[2]) * 1000000ull + static_cast<uint64_t>(pbi[3]);
  check(pext_ns[0] + pext_ns[1] >= pt1 * 1000ull, "peer extended CPU time in nanoseconds >= basic");
  check(strcmp(reinterpret_cast<const char*>(pext.words) + 48, "peer ) worker") == 0, "peer extended name");

  // Unrecoverable procfs sampling failure (EMFILE) on a live peer must return KERN_FAILURE,
  // not fabricated zero CPU times / running state.
  struct rlimit orig_nofile{};
  if (getrlimit(RLIMIT_NOFILE, &orig_nofile) == 0) {
    struct rlimit zero_nofile = orig_nofile;
    zero_nofile.rlim_cur = 0;
    if (setrlimit(RLIMIT_NOFILE, &zero_nofile) == 0) {
      ReplyView pfail{};
      bool parsed = call_thread_info(PeerState::kPort, mig::Kobj::kThread, 3, 10, 8, &pfail);
      (void)setrlimit(RLIMIT_NOFILE, &orig_nofile);
      check(parsed && pfail.ret == kKernFailure, "live peer stat EMFILE returns KERN_FAILURE");
    }
  }

  // Suspended thread reports TH_STATE_STOPPED (2) and suspend_count == 1.
  ThreadHost* pth = peer.th.load(std::memory_order_acquire);
  __atomic_store_n(&pth->suspend_count, 1, __ATOMIC_SEQ_CST);
  ReplyView psusp{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 3, 10, 8, &psusp), "peer suspended parsed");
  int32_t psbi[10];
  memcpy(psbi, psusp.words, sizeof psbi);
  check(psusp.ret == kKernSuccess && psbi[6] == 2 && psbi[8] == 1, "peer suspended state=STOPPED susp=1");
  ucontext_t frame{};
  frame.uc_mcontext.regs[0] = 12;
  frame.uc_mcontext.regs[1] = 34;
  pth->in_call = &frame;
  pth->call_state = 2;
  uint32_t state[68] = {99}, words = 68;
  check(thread_get_state_port(PeerState::kPort, 6, state, &words) == 5 &&
            state[0] == 99 && pth->suspend_count == 1,
        "an unfinished syscall is not a register snapshot and retains its original hold");
  pth->stopped_uc = &frame;
  __atomic_store_n(&pth->stopped, 1, __ATOMIC_SEQ_CST);
  check(thread_get_state_port(PeerState::kPort, 6, state, &words) == 0 &&
            state[0] == 12 && state[2] == 34 && pth->suspend_count == 1,
        "a stopped peer supplies one frame and keeps its original hold");
  __atomic_store_n(&pth->stopped, 0, __ATOMIC_SEQ_CST);
  pth->stopped_uc = nullptr;
  pth->in_call = nullptr;
  pth->call_state = 0;
  __atomic_store_n(&pth->suspend_count, 0, __ATOMIC_SEQ_CST);

  peer.stop.store(true, std::memory_order_release);
  pthread_join(pt, nullptr);

  ReplyView pgone{};
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 3, 10, 8, &pgone), "retired peer reply parsed");
  check(pgone.ret == kKernInvalidArgument, "retired peer returns KERN_INVALID_ARGUMENT");
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 10, 5, 8, &sched) &&
        sched.ret == kKernInvalidArgument, "retired peer timeshare rejected");

  // 4b. mach_port_destroy (MIG 3205) wire validation, kobject checks, and argument forwarding.
  {
    auto call_port_destroy = [](mig::Kobj kind, uint64_t kdata, int32_t kpid, uint32_t bits,
                                uint32_t name, uint32_t payload_bytes, uint32_t* rsize_out,
                                uint32_t* rid_out, int32_t* ret_out) {
      uint8_t body[24] = {0, 0, 0, 0, 1, 0, 0, 0};
      uint32_t hdr_len = 8;
      if (bits & 0x80000000u) {
        memset(body, 0, sizeof body);
        static const uint8_t kNdr[8] = {0, 0, 0, 0, 1, 0, 0, 0};
        memcpy(body + 4, kNdr, 8);  // 0 descriptors + NDR
        memcpy(body + 12, &name, 4);
        hdr_len = 12;
      } else {
        memcpy(body + 8, &name, 4);
      }
      mig::Request rq{};
      rq.bits = bits;
      rq.size = 24 + hdr_len + payload_bytes;
      rq.remote = 0x103;
      rq.local = 0x2003;
      rq.id = 3205;  // MIG_mach_port_destroy
      rq.body = body;
      rq.kobj_data = kdata;
      rq.kobj_pid = kpid;
      if (!mig::parse(rq)) return false;
      trap::Ctx ctx{};
      uint8_t reply[128] = {};
      uint32_t rsize = 0;
      uint64_t notifier = 0;
      mig::serve(ctx, kind, rq, reply, sizeof reply, &rsize, &notifier);
      if (rsize < 36) return false;
      *rsize_out = rsize;
      memcpy(rid_out, reply + 20, 4);
      memcpy(ret_out, reply + 32, 4);
      return true;
    };

    uint32_t rsize = 0, rid = 0;
    int32_t ret = -1;
    ipc::port_destroy_calls = 0;
    ipc::port_destroy_rc = 0;
    check(call_port_destroy(mig::Kobj::kTask, 3, 4242, 0, 0x1503, 4, &rsize, &rid, &ret) &&
              rsize == 36 && rid == 3305 && ret == kKernSuccess &&
              ipc::port_destroy_calls == 1 && ipc::port_destroy_task == 3 &&
              ipc::port_destroy_name == 0x1503 && ipc::port_destroy_pid == 4242,
          "mach_port_destroy forwards task, name, and pid and returns 36-byte reply");

    ipc::port_destroy_rc = 15;  // KERN_INVALID_NAME
    check(call_port_destroy(mig::Kobj::kTask, 3, 4242, 0, 0x9903, 4, &rsize, &rid, &ret) &&
              rsize == 36 && rid == 3305 && ret == 15 && ipc::port_destroy_calls == 2,
          "mach_port_destroy propagates KERN_INVALID_NAME");

    ipc::port_destroy_rc = 0;
    int before = ipc::port_destroy_calls;
    check(call_port_destroy(mig::Kobj::kTask, 3, 4242, 0x80000000u, 0x1503, 4, &rsize, &rid, &ret) &&
              ret == -304 && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects complex request with MIG_BAD_ARGUMENTS");
    check(call_port_destroy(mig::Kobj::kTask, 3, 4242, 0, 0x1503, 0, &rsize, &rid, &ret) &&
              ret == -304 && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects truncated request with MIG_BAD_ARGUMENTS");
    check(call_port_destroy(mig::Kobj::kTask, 3, 4242, 0, 0x1503, 8, &rsize, &rid, &ret) &&
              ret == -304 && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects oversized request with MIG_BAD_ARGUMENTS");
    check(call_port_destroy(mig::Kobj::kHost, 0, -1, 0, 0x1503, 4, &rsize, &rid, &ret) &&
              ret == 16 && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects non-task kobject with KERN_INVALID_TASK");
    check(call_port_destroy(mig::Kobj::kTaskName, 3, 4242, 0, 0x1503, 4, &rsize, &rid, &ret) &&
              ret == kKernInvalidArgument && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects task_name port via MIG kobject filter");
    check(call_port_destroy(mig::Kobj::kTaskInfo, 3, 4242, 0, 0x1503, 4, &rsize, &rid, &ret) &&
              ret == -303 && ipc::port_destroy_calls == before,
          "mach_port_destroy rejects task_info port via MIG kobject filter");
  }

  // 5. Error paths: short buffers, unknown flavor, invalid kobject, unknown port, short request.
  ReplyView err{};
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 3, 9, 8, &err) && err.ret == kKernInvalidArgument,
        "basic short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 5, 8, &err) && err.ret == kKernInvalidArgument,
        "identifier short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 5, 27, 8, &err) && err.ret == kKernInvalidArgument,
        "extended short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 99, 32, 8, &err) && err.ret == kKernInvalidArgument,
        "unknown flavor rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kTask, 3, 10, 8, &err) && err.ret == kKernInvalidArgument,
        "non-thread kobject rejected");
  check(call_thread_info(0x9999, mig::Kobj::kThread, 3, 10, 8, &err) && err.ret == kKernInvalidArgument,
        "unknown port rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 3, 10, 4, &err) && err.ret == kKernInvalidArgument,
        "truncated request rejected");

  // 6. Scheduling flavors validate output capacity before checking the policy.
  ipc::owned_thread = kSelfPort;
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 10, 4, 8, &err) && err.ret == kKernInvalidArgument,
        "timeshare short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 10, 32, 8, &sched) && sched.ret == kKernSuccess &&
            sched.count == 5 && memcmp(sched.words, timeshare, sizeof timeshare) == 0,
        "timeshare priorities and count");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 11, 4, 8, &err) && err.ret == kKernInvalidArgument,
        "RR short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 11, 5, 8, &err) && err.ret == 28,
        "RR returns KERN_INVALID_POLICY");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 12, 3, 8, &err) && err.ret == kKernInvalidArgument,
        "FIFO short count rejected");
  check(call_thread_info(kSelfPort, mig::Kobj::kThread, 12, 4, 8, &err) && err.ret == 28,
        "FIFO returns KERN_INVALID_POLICY");

  // 7. H264SW queries a newly created worker before host_thread_main publishes its TID.
  ipc::owned_thread = ipc::kStartingPort;
  ReplyView start{};
  check(call_thread_info(ipc::kStartingPort, mig::Kobj::kThread, 3, 10, 8, &start) &&
            start.ret == kKernSuccess && start.count == 10 && start.words[0] == 0 && start.words[1] == 0 &&
            start.words[2] == 0 && start.words[3] == 0 && start.words[5] == 1 && start.words[6] == 1,
        "starting worker basic: running with zero CPU time");
  check(call_thread_info(ipc::kStartingPort, mig::Kobj::kThread, 5, 28, 8, &start) &&
            start.ret == kKernSuccess && start.count == 28 && start.words[6] == 1 && start.words[12] == 0,
        "starting worker extended: running without a name");
  check(call_thread_info(ipc::kStartingPort, mig::Kobj::kThread, 10, 5, 8, &start) &&
            start.ret == kKernSuccess && start.count == 5 && memcmp(start.words, timeshare, sizeof timeshare) == 0,
        "starting worker has a timeshare policy");
  check(call_thread_info(ipc::kStartingPort, mig::Kobj::kThread, 4, 6, 8, &err) && err.ret == kKernInvalidArgument,
        "starting worker has no invented identity");
  check(call_thread_info(PeerState::kPort, mig::Kobj::kThread, 10, 5, 8, &err) && err.ret == kKernInvalidArgument,
        "retired worker has no policy");

  // 8. A new executable must register its own dispatch queue offset.
  ipc::owned_thread = kSelfPort;
  {
    const uint64_t saved_tsd = self->tsd;
    self->tsd = 0x16fe00000ull;
    set_dispatchqueue_offset(0xa0ull);
    ReplyView rdq{};
    check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 6, 8, &rdq) && rdq.ret == kKernSuccess,
          "THREAD_IDENTIFIER_INFO with dispatchqueue_offset succeeds");
    uint64_t id_words[3] = {};
    memcpy(id_words, rdq.words, sizeof id_words);
    check(id_words[1] == 0x16fe00000ull && id_words[2] == 0x16fe000a0ull,
          "THREAD_IDENTIFIER_INFO populates dispatch_qaddr = tsd + dispatchqueue_offset");
    set_dispatchqueue_offset(UINT64_MAX);
    check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 6, 8, &rdq) && rdq.ret == kKernSuccess &&
              !rdq.words[4] && !rdq.words[5], "identifier rejects a wrapping slot address");
    set_dispatchqueue_offset(0xa0ull);
    guest_signals_on_exec(nullptr);
    ReplyView rdq0{};
    check(call_thread_info(kSelfPort, mig::Kobj::kThread, 4, 6, 8, &rdq0) && rdq0.ret == kKernSuccess,
          "THREAD_IDENTIFIER_INFO after guest_signals_on_exec succeeds");
    memcpy(id_words, rdq0.words, sizeof id_words);
    check(id_words[2] == 0, "guest_signals_on_exec resets dispatchqueue_offset to 0");
    self->tsd = saved_tsd;

    uint32_t exc[4] = {1, 2, 3, 4}, exc_cnt = 3;
    check(thread_get_state_port(kSelfPort, 7, exc, &exc_cnt) == 4 && exc[0] == 1,
          "ARM_EXCEPTION_STATE64 rejects short output");
    exc_cnt = 4;
    check(thread_get_state_port(kSelfPort, 7, exc, &exc_cnt) == 0 && exc_cnt == 4 &&
              exc[0] == 0 && exc[1] == 0 && exc[2] == 0 && exc[3] == 0,
          "ARM_EXCEPTION_STATE64 answers 4 zero words");
  }

  // 9. task_info (MIG 3405) exact and short capacities for flavors 7, 14, 19, 24, 28.
  {
    auto call_task_info = [](int32_t fl, uint32_t cnt, int32_t* ret_out, uint32_t* cnt_out, uint32_t* first_word) {
      uint8_t body[16] = {0, 0, 0, 0, 1, 0, 0, 0};
      memcpy(body + 8, &fl, 4);
      memcpy(body + 12, &cnt, 4);
      mig::Request rq{};
      rq.size = 40;
      rq.remote = 0x103;
      rq.local = 0x2003;
      rq.id = 3405;  // MIG_task_info_from_user
      rq.kobj_pid = getpid();
      rq.body = body;
      if (!mig::parse(rq)) return false;
      trap::Ctx ctx{};
      uint8_t reply[512] = {};
      uint32_t rsize = 0;
      uint64_t notifier = 0;
      mig::serve(ctx, mig::Kobj::kTask, rq, reply, sizeof reply, &rsize, &notifier);
      memcpy(ret_out, reply + 32, 4);
      if (*ret_out == 0) {
        memcpy(cnt_out, reply + 36, 4);
        if (first_word) memcpy(first_word, reply + 40, 4);
      }
      return true;
    };
    int32_t tret = -1;
    uint32_t tcnt = 0, tw0 = 0;
    check(call_task_info(7, 7, &tret, &tcnt, nullptr) && tret == kKernInvalidArgument,
          "TASK_KERNELMEMORY_INFO (7) rejects short 7-word buffer");
    check(call_task_info(7, 8, &tret, &tcnt, nullptr) && tret == kKernSuccess && tcnt == 8,
          "TASK_KERNELMEMORY_INFO (7) returns 8 words");
    check(call_task_info(13, 1, &tret, &tcnt, nullptr) && tret == kKernInvalidArgument,
          "TASK_SECURITY_TOKEN rejects a short buffer");
    check(call_task_info(13, 2, &tret, &tcnt, &tw0) && tret == kKernSuccess && tcnt == 2 && tw0 == 501,
          "TASK_SECURITY_TOKEN returns the effective uid");
    check(call_task_info(16, 3, &tret, &tcnt, nullptr) && tret == kKernInvalidArgument,
          "TASK_AFFINITY_TAG_INFO rejects a short buffer");
    check(call_task_info(16, 4, &tret, &tcnt, nullptr) && tret == kKernSuccess && tcnt == 4,
          "TASK_AFFINITY_TAG_INFO returns four words");
    check(call_task_info(14, 16, &tret, &tcnt, nullptr) && tret == kKernInvalidArgument,
          "obsolete TASK_SCHED_INFO (14) returns KERN_INVALID_ARGUMENT");
    check(call_task_info(19, 15, &tret, &tcnt, nullptr) && tret == kKernInvalidArgument,
          "TASK_EXTMOD_INFO (19) rejects short 15-word buffer");
    check(call_task_info(19, 16, &tret, &tcnt, nullptr) && tret == kKernSuccess && tcnt == 16,
          "TASK_EXTMOD_INFO (19) returns 16 words");
    check(call_task_info(24, 16, &tret, &tcnt, nullptr) && tret == 46 /*KERN_NOT_SUPPORTED*/,
          "obsolete TASK_TRACE_MEMORY_INFO (24) returns KERN_NOT_SUPPORTED");
    check(call_task_info(28, 1, &tret, &tcnt, &tw0) && tret == kKernSuccess && tcnt == 1 && tw0 == 0x3u,
          "TASK_FLAGS_INFO (28) returns TF_LP64 | TF_64B_DATA");
  }

  // 10. Staged mach_vm_read_overwrite (4808) / vm_read_overwrite (3809) and verified x18 TSD fault recovery.
  {
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    uint64_t gbase = 0;
    for (int step = 0; step < 256; ++step) {
      uint64_t cand = vm::kGuestLo + static_cast<uint64_t>(step) * 0x8000ull;
      void* mp = mmap(reinterpret_cast<void*>(cand), 0x8000, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
      if (mp == reinterpret_cast<void*>(cand)) {
        // Leave the second 16 KiB page unmapped to test cross-page partial reads deterministically.
        munmap(reinterpret_cast<void*>(cand + 0x4000), 0x4000);
        gbase = cand;
        break;
      }
      if (mp != MAP_FAILED) munmap(mp, 0x8000);
    }
    check(gbase != 0, "reserve guest page pair for mach_vm_read_overwrite and TSD tests");
    if (gbase != 0) {
      memobj::write_base = gbase;
      auto remap = [&](uint32_t source, uint32_t copy) {
        uint8_t data[44]{};
        uint64_t size = 0x4000;
        memcpy(data + 8, &size, 8);
        memcpy(data + 28, &gbase, 8);
        memcpy(data + 36, &copy, 4);
        mig::Request rq{};
        rq.id = 3814;
        rq.data = data;
        rq.data_size = sizeof data;
        rq.kobj_pid = getpid();
        rq.nports = 1;
        rq.ports[0] = source;
        trap::Ctx ctx{};
        uint8_t reply[128]{};
        uint32_t n = 0;
        uint64_t notifier = 0;
        mig::serve(ctx, mig::Kobj::kTask, rq, reply, sizeof reply, &n, &notifier);
        int32_t ret;
        memcpy(&ret, reply + 32, 4);
        return ret;
      };
      check(remap(0x203, 1) == 4 && remap(0x103, 0) == 46 && !memobj::remap_calls,
            "legacy remap rejects foreign sources and unsupported shared aliases before mapping");
      check(!remap(0x103, 1) && memobj::remap_calls == 1, "legacy self copy reaches the mapper");
      auto run_read_overwrite = [](uint32_t mig_id, uint64_t src_addr, uint64_t sz, uint64_t dst_addr,
                                   int32_t* ret_out, uint64_t* outsize_out, int32_t pid = getpid()) {
        uint8_t body[32] = {0, 0, 0, 0, 1, 0, 0, 0};
        memcpy(body + 8, &src_addr, 8);
        memcpy(body + 16, &sz, 8);
        memcpy(body + 24, &dst_addr, 8);
        mig::Request rq{};
        rq.size = 24 + sizeof body;
        rq.remote = 0x103;
        rq.local = 0x2003;
        rq.id = mig_id;
        rq.kobj_pid = pid;
        rq.body = body;
        if (!mig::parse(rq)) return false;
        trap::Ctx ctx{};
        uint8_t reply[128] = {};
        uint32_t rsize = 0;
        uint64_t notifier = 0;
        mig::serve(ctx, mig::Kobj::kTask, rq, reply, sizeof reply, &rsize, &notifier);
        memcpy(ret_out, reply + 32, 4);
        if (*ret_out == 0 && outsize_out) memcpy(outsize_out, reply + 36, 8);
        return true;
      };

      const char kSrcText[16] = "vm_read_ok_1234";
      int32_t ret = -1;
      uint64_t outsize = 0;
      check(run_read_overwrite(4808, 0, 0, 0, &ret, &outsize) && ret == kKernSuccess && !outsize,
            "empty overwrite needs no mapped pages");
      check(run_read_overwrite(4808, vm::kGuestLo - 8, 8, gbase, &ret, nullptr) && ret == 1,
            "read source must lie in guest memory");
      memcpy(reinterpret_cast<void*>(gbase), kSrcText, sizeof kSrcText);
      check(run_read_overwrite(4808, gbase, 16, gbase + 256, &ret, nullptr, -1) && ret == 1 &&
                run_read_overwrite(4808, gbase, 16, gbase + 256, &ret, nullptr, getpid() + 1) && ret == 1,
            "missing and retired task pids never fall back to the current slot");
      check(run_read_overwrite(4804, gbase, 16, 0, &ret, nullptr, -1) && ret == 4,
            "mach_vm_read also rejects a missing captured pid");
      check(run_read_overwrite(4808, gbase, sizeof kSrcText, gbase + 256, &ret, &outsize) &&
                ret == kKernSuccess && outsize == sizeof kSrcText &&
                memcmp(reinterpret_cast<void*>(gbase + 256), kSrcText, sizeof kSrcText) == 0,
            "mach_vm_read_overwrite copies bytes into guest buffer");

      // Overlapping same-task range: dst = src + 4 must copy the original pre-write bytes cleanly.
      memcpy(reinterpret_cast<void*>(gbase + 512), "0123456789abcdef", 16);
      check(run_read_overwrite(3809, gbase + 512, 16, gbase + 516, &ret, &outsize) &&
                ret == kKernSuccess && outsize == 16 &&
                memcmp(reinterpret_cast<void*>(gbase + 516), "0123456789abcdef", 16) == 0,
            "vm_read_overwrite stages overlapping same-task range without aliasing");

      // Source spanning [mapped tail, unmapped next page) must fail without modifying sentinel dst.
      memcpy(reinterpret_cast<void*>(gbase + 0x4000 - 8), "TAILBYTE", 8);
      memset(reinterpret_cast<void*>(gbase + 1024), 0xa5, 32);
      check(run_read_overwrite(4808, gbase + 0x4000 - 8, 16, gbase + 1024, &ret, nullptr) &&
                ret == 1 /*KERN_INVALID_ADDRESS*/,
            "mach_vm_read_overwrite across unmapped boundary returns KERN_INVALID_ADDRESS");
      bool untouched = true;
      for (int i = 0; i < 32; ++i)
        if (reinterpret_cast<const uint8_t*>(gbase + 1024)[i] != 0xa5) untouched = false;
      check(untouched, "failed partial mach_vm_read_overwrite leaves destination sentinel untouched");
      check(run_read_overwrite(3809, gbase, 16, gbase + 0x4000 - 8, &ret, nullptr) && ret == 1 &&
                !memcmp(reinterpret_cast<void*>(gbase + 0x4000 - 8), "TAILBYTE", 8),
            "destination crossing into a hole keeps its writable prefix");

      // Verified TSD fault recovery vs unrelated null store with x18 == 0.
      auto* code = reinterpret_cast<uint32_t*>(gbase + 2048);
      code[0] = 0xAA1203E8u;  // mov x8, x18 (rewritten mrs x8, tpidrro_el0)
      code[1] = 0x927DF108u;  // and x8, x8, #-8
      code[2] = 0xF9401D00u;  // ldr x0, [x8, #0x38]
      ucontext_t uc{};
      uc.uc_mcontext.pc = gbase + 2048 + 8;
      uc.uc_mcontext.regs[18] = 0;
      uc.uc_mcontext.regs[8] = 0;
      check(try_heal_zero_x18_tsd_fault(&uc, 0x38, 0x16fe00003ull) &&
                uc.uc_mcontext.regs[18] == 0x16fe00003ull &&
                uc.uc_mcontext.regs[8] == 0x16fe00000ull,
            "try_heal_zero_x18_tsd_fault heals verified rewritten TPIDRRO_EL0 sequence");
      for (uint32_t clobber : {0xA9402020u, 0xF8008500u, 0xF8408D00u, 0xD61F0020u}) {
        code[1] = clobber;  // LDP Rt2, post-index store, pre-index load, indirect branch
        uc.uc_mcontext.regs[18] = uc.uc_mcontext.regs[8] = 0;
        check(!try_heal_zero_x18_tsd_fault(&uc, 0x38, 0x16fe00003ull) &&
                  !uc.uc_mcontext.regs[18] && !uc.uc_mcontext.regs[8],
              "unproven TSD register chain leaves saved registers unchanged");
      }

      code[4] = 0xD2800000u;  // movz x0, #0
      code[5] = 0xF9000001u;  // str x1, [x0]
      ucontext_t uc_null{};
      uc_null.uc_mcontext.pc = gbase + 2048 + 20;
      uc_null.uc_mcontext.regs[18] = 0;
      uc_null.uc_mcontext.regs[0] = 0;
      check(!try_heal_zero_x18_tsd_fault(&uc_null, 0, 0x16fe00003ull) &&
                uc_null.uc_mcontext.regs[18] == 0 && uc_null.uc_mcontext.regs[0] == 0,
            "try_heal_zero_x18_tsd_fault rejects unrelated null store when x18 is cleared");

      uc_null.uc_mcontext.pc = gbase + 0x4000;
      check(!try_heal_zero_x18_tsd_fault(&uc_null, 0, gbase),
            "unmapped instruction fetch leaves the saved context alone");
      munmap(reinterpret_cast<void*>(gbase), 0x4000);
    }
  }

  printf(failures ? "FAILED\n" : "done\n");
  return failures != 0;
}
