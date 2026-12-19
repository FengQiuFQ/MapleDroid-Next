// SPDX-License-Identifier: GPL-3.0-or-later

#include "proc.h"

#include "battery.h"
#include "bili_client.h"
#include "bluetooth.h"
#include "bsd_aio.h"
#include "fileport.h"
#include "gpu.h"
#include "hostlink.h"
#include "identity.h"
#include "panel_clients.h"
#include "iokit.h"
#include "iosurface.h"
#include "torch.h"
#include "wifi.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

#include "commpage.h"
#include "darwin.h"
#include "ipc.h"
#include "kevent.h"
#include "loader.h"
#include "log.h"
#include "path.h"
#include "fairplay.h"
#include "sensors.h"
#include "shm.h"
#include "signals.h"
#include "threads.h"
#include "vm.h"

namespace idroid::proc {
const char* g_guest_env[16];
bool g_guest_env_all[16];
int g_nguest_env = 0;
bool g_sileo_enabled = false;
bool g_tweaks_enabled = false;
const char* g_panel_env = nullptr;
namespace {

namespace d = idroid::darwin;

pid_t fork_guest() {
  // Settle queue aliases before taking any locks used by close/dup.
  // Unrelated lingering sockets need not delay either fork or spawn.
  kevent::FdChange snapshot(-1, -1, kevent::FdChange::Drain::Queues);
  battery::before_fork();
  hostlink::battery_before_fork();
  hostlink::volume_before_fork();
  torch::before_fork();
  hostlink::torch_before_fork();
  wifi::before_fork();
  hostlink::wifi_before_fork();
  fileport::before_fork();
  trap::necp_before_fork();
  gpu::before_fork();
  iosurface::before_fork();
  vm::before_fork();
  probes_before_fork();
  pid_t child = ::fork();
  const int saved_errno = errno;
  probes_after_fork();
  vm::after_fork();
  if (child == 0) {
    shm::reset_after_fork();
    path::fork_child();
  }
  iosurface::after_fork(child == 0);
  gpu::after_fork(child == 0);
  trap::necp_after_fork();
  fileport::after_fork(child == 0);
  hostlink::wifi_after_fork(child == 0);
  wifi::after_fork(child == 0);
  hostlink::torch_after_fork(child == 0);
  torch::after_fork(child == 0);
  hostlink::volume_after_fork(child == 0);
  hostlink::battery_after_fork(child == 0);
  battery::after_fork(child == 0);
  errno = saved_errno;
  return child;
}

struct DyldInfo {
  uint64_t addr, size;
  bool finalized;
};

struct Proc {
  DyldInfo dyld;
  bool used;
  bool exited;
  int32_t pid;
  int32_t ppid;
  int32_t pgid;
  int32_t sid;
  int32_t host_pid;
  int32_t host_pgid;
  int32_t task;
  int32_t status;
  int32_t suspend_count;          // > 0: held before entering guest code
  std::atomic<uint32_t> suspend_seq;
  uint32_t execs;                 // EVFILT_PROC: images entered (NOTE_EXEC)
  uint32_t forks;                 // children created (NOTE_FORK)
  char path[path::kMax];
  ExecImage image;                // the file the executable was mapped from (see proc.h)
  char comm[17];                  // the executable's name (p_comm, MAXCOMLEN), from its full path
  Cred cred;                      // inherited by spawned children
  uint32_t persona;               // kNoPersona, or the persona it was spawned into (inherited)
  int32_t asid;                   // audit session id (default 100000, inherited)
  bool task_gone;                 // its task (port space) has been destroyed
  bool sandboxed;                 // a sandbox profile was applied to it (inherited); see set_sandboxed
  bool tweak_injected;            // managed opt-in injector applied by ikernel
  uint8_t tweak_daemon;           // 1 + its entry in Table::tweak_daemons, where it was applied as to a
                                  // daemon a tweak names (by the name it was started under)
  uint32_t child_exited;          // nonzero when a child exited (for lock-free SIGCHLD autoreap)
  char container[512];            // sandbox data container path, if containerized
  char pending_container[512];    // issued to this pid, not inherited on fork or spawn
  char cwd[512];                  // process-wide virtual guest working directory (inherited)
  uint64_t coalition_id[2];       // resource (0) and jetsam (1) coalition ids (inherited)
  uint64_t start_abstime;         // mach_absolute_time when this process started
  uint64_t tcp_rx_bytes, tcp_tx_bytes, tcp_rx_packets, tcp_tx_packets;
  uint64_t udp_rx_bytes, udp_tx_bytes, udp_rx_packets, udp_tx_packets;
};

constexpr int kMaxTweakDaemons = 64;
// A daemon that crashed this often with tweaks starts without them until the next boot.
constexpr uint32_t kTweakDaemonCrashes = 3;

struct Table {
  Transfers transfers;
  shm::Lock lock;
  std::atomic<uint32_t> events;  // bumped on every exec, fork and exit (EVFILT_PROC)
  void* slots[8];                // shared kernel objects other modules keep (by name below)
  int32_t next_pid;
  std::atomic<MemoryPressure> pressure;  // shared across guest processes
  std::atomic<int> proc_hi;  // one past the highest slot ever reserved, raised under lock
  std::atomic<uint32_t> sb_tweak_crashes;  // consecutive startup crashes of tweak-injected SpringBoard
  std::atomic<int64_t> sb_last_exec_ns;    // steady_clock ns of last SpringBoard exec
  bool sb_culprit_exact;                   // true if sb_culprit came directly from a crash backtrace
  char sb_culprit[256];                    // culprit tweak .dylib name(s) recorded before safe mode
  // The daemons tweaks ask to be loaded into (load_tweak_daemons), each with the times it
  // crashed with them in this boot.
  uint32_t tweak_daemon_count;
  struct TweakDaemon {
    char name[48];  // the executable's name, as a tweak's filter gives it
    std::atomic<uint32_t> crashes;
  } tweak_daemons[kMaxTweakDaemons];
  Proc procs[kMaxProcs];  // a slot stays taken until the process is reaped
};

static_assert(std::atomic<MemoryPressure>::is_always_lock_free);
static_assert(sizeof(std::atomic<MemoryPressure>) == sizeof(std::atomic<int32_t>));
Table* g;
int g_self = 0;  // slot (== task) of this process

Proc& self() { return g->procs[g_self]; }

// Even reading unused slots faults in pages of the shared memfd. Never shrink
// the bound: holes can be reused and exited children remain until reaped.
static_assert(std::atomic<int>::is_always_lock_free);
std::span<Proc> allocated_procs() {
  return {g->procs, static_cast<size_t>(g->proc_hi.load(std::memory_order_relaxed))};
}

Proc& new_child(int slot) {
  // Reserve the range before the child can publish its host pid.
  if (slot >= g->proc_hi.load(std::memory_order_relaxed))
    g->proc_hi.store(slot + 1, std::memory_order_release);
  Proc& p = g->procs[slot];
  memset(static_cast<void*>(&p), 0, sizeof p);
  p.used = true;
  return p;
}

// Where iOS has the apps that are installed, its own and others', each with its extensions.
constexpr char kAppsDir[] = "/var/containers/Bundle/Application/";

// Whether the Sandbox policy lets this process make another one (XNU asks it in fork1(), for
// fork() and for posix_spawn()). The profile of apps does not. They rely on it: many call fork()
// to see whether it fails, and a child that was made all the same cannot use the frameworks of its
// parent and ends on a fault. An app whose signature asks for no sandbox may.
bool may_fork() {
  if (!strstr(self().path, kAppsDir)) return true;
  char value[16];
  return trap::entitlement(self().path, "com.apple.private.security.no-sandbox", value, sizeof value);
}

// This process's host descriptor on its executable (ExecImage::fd), at a high number the
// guest does not use (as fileports keep theirs). A fork's child inherits it with the image.
int g_image_fd = -1;
// Replaced on every exec, even when the new program has the same path.
std::atomic<int> g_location_reader{-1};
uint64_t g_image_generation;  // process-local, under g->lock
const char* g_bili_profile = nullptr;

// Under the process lock, claim the task once. The IPC slot and the process
// table entry have independent lifetimes. Destroy the task after unlocking.
int take_task(Proc& p) {
  if (p.task_gone) return -1;
  p.task_gone = true;
  return p.task;
}

// A failed fork (host == 0), or a child reaped after a failed spawn. A watcher
// or a concurrent wait4 may already have retired the task or the process.
void discard_child(int pslot, int slot, int32_t pid, pid_t host) {
  int task;
  {
    shm::Hold h(g->lock);
    Proc& p = g->procs[pslot];
    if (!p.used || p.pid != pid || p.host_pid != host || p.task != slot) return;
    p.exited = true;
    p.used = false;
    task = take_task(p);
  }
  if (task >= 0) ipc::task_destroy(task, pid);
}

// p_comm as XNU sets it at exec: the last component of the full path, before `path` may
// cut it off.
void set_comm(Proc& p, const char* full_path) {
  const char* base = strrchr(full_path, '/');
  snprintf(p.comm, sizeof p.comm, "%s", base ? base + 1 : full_path);
}

// An exec of a running process (not a spawned child's first image): NOTE_EXEC.
void note_exec() {
  {
    shm::Hold h(g->lock);
    self().dyld = {};  // Never report the old image after NOTE_EXEC.
    self().execs++;
  }
  shm::wake_all(&g->events);
}

Proc* by_pid(int32_t pid) {
  for (auto& p : allocated_procs())
    if (p.used && p.pid == pid) return &p;
  return nullptr;
}

// posix_spawn's persona attributes (_posix_spawn_persona_info: id, flags, uid, gid): the
// process enters the persona, with the ids the flags name (POSIX_SPAWN_PERSONA_UID/GID).
void adopt_persona(Proc& p, const uint32_t* info) {
  p.persona = info[0];
  if (info[1] & 0x10000) p.cred.ruid = p.cred.euid = p.cred.svuid = info[2];
  if (info[1] & 0x20000) p.cred.rgid = p.cred.egid = p.cred.svgid = info[3];
}

Proc* by_host_pid(int32_t hp) {
  for (auto& p : allocated_procs())
    if (p.used && p.host_pid == hp) return &p;
  return nullptr;
}

// True when --only names this program (or is not given).
bool only_matches(const char* gpath) {
  if (!g_log_only[0]) return true;
  const char* base = strrchr(gpath, '/');
  base = base ? base + 1 : gpath;
  size_t n = strlen(base);
  for (const char* p = g_log_only; *p;) {
    const char* e = strchr(p, ',');
    size_t len = e ? static_cast<size_t>(e - p) : strlen(p);
    if (len == n && strncmp(p, base, n) == 0) return true;
    p += len + (e ? 1 : 0);
  }
  return false;
}

// The strings added to a program's environment, into `out` (room for 18): the --system-env
// ones, the --guest-env ones unless --only names other programs (some daemons do not survive
// a changed environment), and the panel's, which every program gets. Returns how many.
int guest_env(const char* gpath, const char** out) {
  int n = 0;
  const bool traced = only_matches(gpath);
  for (int i = 0; i < g_nguest_env; ++i) {
    if (!g_guest_env_all[i] && !traced) continue;
    // A later one of the same name that this program gets replaces this one (ikernel.args,
    // which follows the app's options, overrides them): a guest's getenv finds the first.
    const char* eq = strchr(g_guest_env[i], '=');
    size_t len = eq ? static_cast<size_t>(eq - g_guest_env[i]) + 1 : strlen(g_guest_env[i]) + 1;
    bool replaced = false;
    for (int j = i + 1; j < g_nguest_env && !replaced; ++j)
      replaced = (g_guest_env_all[j] || traced) && strncmp(g_guest_env[i], g_guest_env[j], len) == 0;
    if (!replaced) out[n++] = g_guest_env[i];
  }
  if (!strcmp(gpath, "/usr/sbin/bluetoothd") && bluetooth::enabled()) {
    bool specified = false;
    for (int i = 0; i < n; ++i)
      if (!strncmp(out[i], "BT_HCI_TRANSPORT=", 17)) specified = true;
    if (!specified) out[n++] = "BT_HCI_TRANSPORT=VIRT:VIRT:/dev/idroid-bt";
  }
  if (g_panel_env) out[n++] = g_panel_env;
  // The Maps widget can request a snapshot before loading Metal. Load its MapKit
  // adapter at exec, only where installed and without replacing a developer's override.
  if (identity::phone() &&
      std::string_view(gpath).ends_with("/Maps.app/PlugIns/GeneralMapsWidget.appex/GeneralMapsWidget")) {
    for (int i = 0; i < n; ++i)
      if (std::string_view(out[i]).starts_with("DYLD_INSERT_LIBRARIES=")) return n;
    char host[path::kMax];
    if (path::resolve("/usr/libexec/idroid-map-snapshot.dylib", true, host) == 0 && access(host, R_OK) == 0)
      out[n++] = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-map-snapshot.dylib";
  }
  // Leave explicit developer overrides alone, including those used for tracing.
  if (identity::phone() && panel::motion_client(gpath)) {
    for (int i = 0; i < n; ++i)
      if (std::string_view(out[i]).starts_with("DYLD_INSERT_LIBRARIES=")) return n;
    char host[path::kMax];
    if (path::resolve("/usr/libexec/idroid-sensors.dylib", true, host) == 0 && access(host, R_OK) == 0)
      out[n++] = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-sensors.dylib";
  }
  return n;
}

// Leave space for guest_env without copying the snapshot a second time.
constexpr size_t kExtraEnv = 18;
char** copy_strings(uint64_t arr, char*** append = nullptr) {
  const uint64_t* v = reinterpret_cast<const uint64_t*>(arr);
  size_t n = 0;
  while (v && v[n]) ++n;
  char** r = static_cast<char**>(calloc(n + (append ? kExtraEnv : 0) + 1, sizeof(char*)));
  size_t used = 0;
  for (size_t i = 0; i < n; ++i) {
    if (append && panel::bili_inherited(v[i])) continue;  // only envp, never argv
    r[used++] = strdup(reinterpret_cast<const char*>(v[i]));
  }
  if (append) *append = r + used;
  return r;
}

const int kSigMap[][2] = {  // Darwin, Linux (those that differ)
    {7, 0} /*SIGEMT*/, {10, SIGBUS}, {12, SIGSYS}, {16, SIGURG}, {17, SIGSTOP}, {18, SIGTSTP},
    {19, SIGCONT}, {20, SIGCHLD}, {23, SIGIO}, {29, 0} /*SIGINFO*/, {30, SIGUSR1}, {31, SIGUSR2},
    {21, SIGTTIN}, {22, SIGTTOU}, {24, SIGXCPU}, {25, SIGXFSZ}, {26, SIGVTALRM}, {27, SIGPROF},
    {28, SIGWINCH}};

int wait_status_to_darwin(int st) {
  if (WIFSIGNALED(st)) return (st & ~0x7f) | (linux_signal_to_darwin(WTERMSIG(st)) & 0x7f);
  if (WIFSTOPPED(st)) return (linux_signal_to_darwin(WSTOPSIG(st)) << 8) | 0x7f;
  return st;
}

}  // namespace

int darwin_signal_to_linux(int sig) {
  for (auto& m : kSigMap)
    if (m[0] == sig) return m[1];
  return sig;
}

int linux_signal_to_darwin(int sig) {
  for (auto& m : kSigMap)
    if (m[1] == sig && m[1]) return m[0];
  return sig;
}

namespace {
const char* const kSlotNames[8] = {"personas", "audit", "loopback"};
}

void* shared_slot(const char* name, size_t size) {
  for (int i = 0; i < 8; ++i)
    if (kSlotNames[i] && strcmp(kSlotNames[i], name) == 0) {
      // Made by the first process (before any fork), so every process has the same pointer.
      if (!g->slots[i]) g->slots[i] = shm::alloc(size);
      return g->slots[i];
    }
  return nullptr;
}

// The daemons tweaks are loaded into, besides SpringBoard and the apps: those a tweak's
// filter names by executable. fwprep lists them before the boot (tools/fwprep/pkgjobs.go),
// one name a line; a tweak installed later reaches a daemon at the next boot.
void load_tweak_daemons() {
  if (!g || !g_tweaks_enabled) return;
  char hp[path::kMax];
  if (path::resolve("/System/Library/Caches/idroid/tweak-daemons", true, hp) != 0) return;
  int fd = open(hp, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  char buf[kMaxTweakDaemons * 48];
  ssize_t n = read(fd, buf, sizeof buf - 1);
  close(fd);
  if (n <= 0) return;
  buf[n] = 0;
  for (char* line = buf; line && *line && g->tweak_daemon_count < kMaxTweakDaemons;) {
    char* nl = strchr(line, '\n');
    if (nl) *nl = 0;
    // Never launchd, which every process hangs on, nor iDroid's own daemons.
    if (*line && !strchr(line, '/') && strlen(line) < sizeof g->tweak_daemons[0].name &&
        strcmp(line, "launchd") != 0 && strncmp(line, "idroid-", 7) != 0) {
      snprintf(g->tweak_daemons[g->tweak_daemon_count++].name, sizeof g->tweak_daemons[0].name, "%s", line);
      logf("ikernel: tweaks may be loaded into %s", line);
    }
    line = nl ? nl + 1 : nullptr;
  }
}

// The entry, counted from 1, of the daemon a program is started as, if tweaks ask for it
// (0: they do not).
uint8_t tweak_daemon(const char* gpath) {
  if (!g || !g->tweak_daemon_count) return 0;
  const char* base = strrchr(gpath, '/');
  base = base ? base + 1 : gpath;
  for (uint32_t i = 0; i < g->tweak_daemon_count; ++i)
    if (strcmp(g->tweak_daemons[i].name, base) == 0) return static_cast<uint8_t>(i + 1);
  return 0;
}

void init_first(int32_t pid) {
  g_bili_profile = getenv("IDROID_PANEL_BILI_PROFILE");
  g = shm::make<Table>();
  g->proc_hi = 1;
  g->next_pid = pid + 1;
  g->pressure.store({80, false});  // until the first pressure look, as this level always answered
  shared_slot("personas", 32 * 1024);
  shared_slot("audit", 16 * 1024);
  shared_slot("loopback", kLoopbackPorts * sizeof(shm::Lock));
  Proc& p = g->procs[0];
  p.used = true;
  p.pid = pid;
  p.ppid = 0;
  p.pgid = pid;
  p.sid = pid;
  p.host_pid = getpid();
  p.host_pgid = static_cast<int32_t>(getpgrp());
  p.task = 0;
  p.persona = kNoPersona;
  p.asid = 100000;
  snprintf(p.cwd, sizeof p.cwd, "/");
  p.coalition_id[0] = 1;
  p.coalition_id[1] = 2;
  p.start_abstime = commpage::absolute_time();
  g_self = 0;
}

int32_t self_pid() { return self().pid; }
Transfers& transfers() { return g->transfers; }

std::atomic<uint32_t>* events_word() { return g ? &g->events : nullptr; }

bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  *execs = p->execs;
  *forks = p->forks;
  *exited = p->exited;
  *status = p->status;
  return true;
}

int task_of_pid(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p && !p->exited ? p->task : -1;
}

bool location_reader() {
  for (;;) {
    const int cached = g_location_reader.load(std::memory_order_acquire);
    if (cached >= 0) return cached != 0;
    char executable[path::kMax];
    uint64_t generation;
    {
      shm::Hold h(g->lock);
      generation = g_image_generation;
      snprintf(executable, sizeof executable, "%s", self().path);
    }
    // entitlement() takes the process lock itself. An exec can replace the
    // image during this lookup, even with another file at the same path.
    char value[8];
    const bool allowed = trap::entitlement(executable, sensors::kReaderEntitlement, value, sizeof value);
    shm::Hold h(g->lock);
    if (generation != g_image_generation) continue;
    g_location_reader.store(allowed, std::memory_order_release);
    return allowed;
  }
}

int record_exec_image(const char* gpath, char* host_out, std::string* inject_libs,
                      bool managed_tweak, uint8_t tweak_daemon_id) {
  ExecImage img = {};
  img.host_pid = getpid();
  img.fd = -1;
  char resolved[path::kMax];
  int error = path::resolve(gpath, true, host_out, resolved);
  // Match XNU's vn_getpath(p_textvp) so PROC_PIDPATHINFO and dyld executable_path agree
  // (e.g. both report /private/var/... instead of /var/...).
  if (error) snprintf(resolved, sizeof resolved, "%s", gpath);
  int fd = -1;
  if (!error) {
    const int flags = path::has_nofollow_prefix(gpath) ? O_NOFOLLOW : 0;
    fd = open(host_out, O_RDONLY | O_CLOEXEC | flags);
    if (fd < 0) error = d::err(errno);
  }
  struct stat st;
  if (fd >= 0 && fstat(fd, &st) == 0) {
    img.dev = st.st_dev;
    img.ino = st.st_ino;
    img.size = static_cast<uint64_t>(st.st_size);
    img.mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
    img.fd = fcntl(fd, F_DUPFD_CLOEXEC, fileport::kPrivate);
  }
  if (inject_libs) {
    inject_libs->clear();
    if (!error) img.auto_dyld_inject = fairplay::find_dyld_inject(resolved, inject_libs);
  }
  {
    shm::Hold h(g->lock);
    if (g_image_fd >= 0) close(g_image_fd);
    g_image_fd = img.fd;
    snprintf(g_exe_path, sizeof g_exe_path, "%s", resolved);
    snprintf(self().path, sizeof self().path, "%s", resolved);
    set_comm(self(), g_exe_path);
    img.managed_tweak_inject = !error && managed_tweak;
    self().image = img;
    self().tweak_injected = img.managed_tweak_inject;
    self().tweak_daemon = img.managed_tweak_inject ? tweak_daemon_id : 0;
    ++g_image_generation;
    g_location_reader.store(-1, std::memory_order_release);
  }
  return error ? -error : fd;
}

static bool trace_boot_proc(const char* path) {
  if (!path || !*path) return false;
  const char* s = strrchr(path, '/');
  const char* b = s ? s + 1 : path;
  static const char* const kNames[] = {
      "SpringBoard", "backboardd", "runningboardd", "securityd",
      "keybagd", "lsd", "containermanagerd", "trustd",
      "iconservicesagent", "idroid-installd", "chronod", "mobileactivationd",
      "fairplayd.H2", "sapd-ios", "fairplayd.A2", "adid", "akd", "appleaccountd",
      "amsaccountsd", "amsengagementd", "appstored", "itunesstored",
      "devicecheckd", "apsd", "cloudd", "AppStore", "Weather", "WeatherWidget"
  };
  for (const char* n : kNames) {
    if (strcmp(b, n) == 0) return true;
  }
  return false;
}


const char* spawn_home(const char* explicit_path, const char* const* envp) {
  if (explicit_path[0]) return explicit_path;
  auto container = [](std::string_view v) {
    return v.starts_with("/private/var/mobile/Containers/Data/") ||
           v.starts_with("/var/mobile/Containers/Data/") ||
           v.starts_with("/private/var/containers/Data/");
  };
  const char* home = nullptr;
  for (auto p = envp; p && *p; ++p) {
    if (!strncmp(*p, "CFFIXED_USER_HOME=", 18) && container(*p + 18)) return *p + 18;
    if (!home && !strncmp(*p, "HOME=", 5) && container(*p + 5)) home = *p + 5;
  }
  return home;
}

struct PreparedScript {
  char path[path::kMax];
  std::vector<std::string> args;
  std::vector<const char*> argv;
};

// The syscall preflight and startup share the same parser. A successful
// preflight passes its selection to entry, rather than probing it a second time
// after retiring the old image. The loader still validates the opened image.
static int prepare_script(const char* input, const char* const* argv,
                          PreparedScript& prepared, const char* cwd = nullptr) {
  if (snprintf(prepared.path, sizeof prepared.path, "%s", input) >= static_cast<int>(sizeof prepared.path))
    return d::ENAMETOOLONG_;
  int argc = 0;
  while (argv && argv[argc]) ++argc;
  // Support #! shebang scripts (e.g. dpkg maintainer scripts, /var/jb CLI scripts).
  for (int depth = 0; g_sileo_enabled && depth <= 4; ++depth) {
    char host_path[path::kMax];
    if (path::resolve(prepared.path, true, host_path, nullptr, cwd) != 0) break;
    int sfd = open(host_path, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) break;
    char hdr[256];
    ssize_t n = read(sfd, hdr, sizeof hdr - 1);
    close(sfd);
    if (n < 2 || hdr[0] != '#' || hdr[1] != '!') break;
    if (depth == 4) return d::ELOOP_;
    hdr[n] = '\0';
    char* nl = strpbrk(hdr, "\r\n");
    if (nl) *nl = '\0';
    char* p = hdr + 2;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) break;
    char* interp = p;
    while (*p && *p != ' ' && *p != '\t') ++p;
    char* opt = nullptr;
    if (*p) {
      *p++ = '\0';
      while (*p == ' ' || *p == '\t') ++p;
      if (*p) {
        opt = p;
        char* end = opt + strlen(opt);
        while (end > opt && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
      }
    }
    const char* resolved_interp = interp;
    char check_host[path::kMax];
    if (path::resolve(resolved_interp, true, check_host) != 0 || access(check_host, R_OK) != 0) {
      if (strcmp(interp, "/bin/sh") == 0 &&
          path::resolve("/var/jb/bin/sh", true, check_host) == 0 && access(check_host, R_OK) == 0) {
        resolved_interp = "/var/jb/bin/sh";
      } else if (strcmp(interp, "/bin/bash") == 0 &&
                 path::resolve("/var/jb/bin/bash", true, check_host) == 0 && access(check_host, R_OK) == 0) {
        resolved_interp = "/var/jb/bin/bash";
      } else if (strcmp(interp, "/usr/bin/env") == 0 &&
                 path::resolve("/var/jb/usr/bin/env", true, check_host) == 0 && access(check_host, R_OK) == 0) {
        resolved_interp = "/var/jb/usr/bin/env";
      }
    }
    if (int e = path::resolve(resolved_interp, true, check_host)) return e;
    if (access(check_host, X_OK) != 0) return d::err(errno);
    std::vector<std::string> expanded;
    expanded.emplace_back(resolved_interp);
    if (opt) expanded.emplace_back(opt);
    expanded.emplace_back(prepared.path);
    for (int i = 1; i < argc; ++i) expanded.emplace_back(argv[i]);
    prepared.args = std::move(expanded);
    prepared.argv.clear();
    for (const auto& value : prepared.args) prepared.argv.push_back(value.c_str());
    prepared.argv.push_back(nullptr);
    argv = prepared.argv.data();
    argc = static_cast<int>(prepared.args.size());
    snprintf(prepared.path, sizeof prepared.path, "%s", resolved_interp);
  }

  if (g_sileo_enabled) {
    char host[path::kMax], canonical[path::kMax];
    if (int e = path::resolve(prepared.path, true, host, canonical, cwd)) return e;
    if (prepared.argv.empty() && access(host, X_OK)) return d::err(errno);
    snprintf(prepared.path, sizeof prepared.path, "%s", canonical);
  }
  return 0;
}

[[noreturn]] static void enter_exec(const char* path_in, const char* const* argv, const char* const* envp,
                       char** append, const char* spawn_container);

void exec_image(const char* path_in, const char* const* argv, const char* const* envp,
                char** append, const char* spawn_container) {
  PreparedScript prepared;
  if (prepare_script(path_in, argv, prepared)) {
    on_exit(127 << 8);
    _exit(127);
  }
  enter_exec(prepared.path, prepared.argv.empty() ? argv : prepared.argv.data(), envp, append, spawn_container);
}

[[noreturn]] static void enter_exec(const char* path_in, const char* const* argv, const char* const* envp,
                       char** append, const char* spawn_container) {
  char path_buf[path::kMax];
  snprintf(path_buf, sizeof path_buf, "%s", path_in);
  int argc = 0;
  while (argv && argv[argc]) ++argc;

  if (append) {
    char host_path[path::kMax], canonical[path::kMax];
    const char* target = path::resolve(path_buf, true, host_path, canonical) ? path_buf : canonical;
    const char* added[kExtraEnv];
    const int n = guest_env(target, added);
    for (int i = 0; i < n; ++i) append[i] = strdup(added[i]);
    if (n && spawn_container && !spawn_container[0]) {
      if (const char* home = spawn_home(spawn_container, envp)) set_container(0, home);
    }
  }
  int nenv = 0;
  while (envp && envp[nenv]) ++nenv;
  const char* tweak_lib = nullptr;
  uint8_t injected_daemon = 0;
  // Opt-in rootless ElleKit / TweakInject injection into SpringBoard, UIKit apps and the
  // daemons tweaks name (load_tweak_daemons). Disabled by default. Both --sileo and --tweaks must be enabled; a guest process
  // setting DYLD_INSERT_LIBRARIES itself does not activate managed injection.
  {
    bool safe_mode_env = false;
    for (int i = 0; i < nenv; ++i) {
      if (strcmp(envp[i], "_SafeMode=1") == 0 || strcmp(envp[i], "_MSSafeMode=1") == 0) {
        safe_mode_env = true;
      }
    }

    auto is_tweak_target = [](const char* p) -> bool {
      if (strcmp(p, "/System/Library/CoreServices/SpringBoard.app/SpringBoard") == 0) return true;
      if (!strstr(p, ".app/")) return false;
      return strncmp(p, "/Applications/", 14) == 0 ||
             strncmp(p, "/System/Applications/", 21) == 0 ||
             strncmp(p, "/var/containers/Bundle/Application/", 35) == 0 ||
             strncmp(p, "/private/var/containers/Bundle/Application/", 43) == 0 ||
             strncmp(p, "/var/jb/Applications/", 21) == 0 ||
             strncmp(p, "/private/var/jb/Applications/", 29) == 0;
    };
    auto host_exists = [](const char* gpath) -> bool {
      char hp[path::kMax];
      return path::resolve(gpath, true, hp) == 0 && access(hp, R_OK) == 0;
    };
    auto dir_has_dylib = [](const char* gdir) -> bool {
      char hp[path::kMax];
      if (path::resolve(gdir, true, hp) != 0) return false;
      DIR* dir = opendir(hp);
      if (!dir) return false;
      bool found = false;
      while (dirent* e = readdir(dir)) {
        size_t l = strlen(e->d_name);
        if (l > 6 && strcmp(e->d_name + l - 6, ".dylib") == 0) {
          found = true;
          break;
        }
      }
      closedir(dir);
      return found;
    };

    const bool tweaks_opt_in = g_tweaks_enabled && g_sileo_enabled;
    const bool is_springboard =
        strcmp(path_buf, "/System/Library/CoreServices/SpringBoard.app/SpringBoard") == 0;
    const bool safe_mode_active =
        tweaks_opt_in && g && g->sb_tweak_crashes.load(std::memory_order_acquire) >= 2;
    if (tweaks_opt_in && is_springboard && g) {
      const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
      g->sb_last_exec_ns.store(now_ns, std::memory_order_release);
      uint32_t crashes = g->sb_tweak_crashes.load(std::memory_order_acquire);
      if (crashes >= 2) {
        char culprit[256] = {};
        bool exact = false;
        {
          shm::Hold h(g->lock);
          snprintf(culprit, sizeof culprit, "%s", g->sb_culprit);
          exact = g->sb_culprit_exact;
        }
        logf("ikernel: SpringBoard crashed %u times with tweaks (culprit: %s); booting SpringBoard in safe mode",
             crashes, culprit[0] ? culprit : "unknown");
        char dir_hp[path::kMax], part_hp[path::kMax], final_hp[path::kMax];
        if (path::resolve("/private/var/idroid", true, dir_hp) == 0) mkdir(dir_hp, 0755);
        if (path::resolve("/private/var/idroid/safe-mode.txt.part", false, part_hp) == 0 &&
            path::resolve("/private/var/idroid/safe-mode.txt", false, final_hp) == 0) {
          int sfd = open(part_hp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
          if (sfd >= 0) {
            char msg[384];
            int n = snprintf(msg, sizeof msg, "crashes=%u\nexact=%d\nculprit=%s\n",
                             crashes, exact ? 1 : 0, culprit[0] ? culprit : "unknown");
            if (n > 0) (void)write(sfd, msg, static_cast<size_t>(n));
            close(sfd);
            rename(part_hp, final_hp);
          }
        }
      }
    }

    // A daemon a tweak's filter names, unless it has kept crashing with tweaks in this boot.
    const uint8_t daemon = tweaks_opt_in && self().pid != 1 ? tweak_daemon(path_buf) : 0;
    const bool daemon_target =
        daemon && g->tweak_daemons[daemon - 1].crashes.load(std::memory_order_acquire) < kTweakDaemonCrashes;
    if (tweaks_opt_in && !safe_mode_env && !safe_mode_active && (is_tweak_target(path_buf) || daemon_target) &&
        !host_exists("/var/mobile/.eksafemode") &&
        !host_exists("/var/jb/var/mobile/.eksafemode") &&
        !host_exists("/var/jb/usr/lib/ellekit/.safemode")) {
      const char* injector = nullptr;
      if (host_exists("/var/jb/usr/lib/TweakInject.dylib"))
        injector = "/var/jb/usr/lib/TweakInject.dylib";
      else if (host_exists("/var/jb/usr/lib/ellekit/libinjector.dylib"))
        injector = "/var/jb/usr/lib/ellekit/libinjector.dylib";
      if (injector && (dir_has_dylib("/var/jb/usr/lib/TweakInject") ||
                       dir_has_dylib("/var/jb/Library/MobileSubstrate/DynamicLibraries"))) {
        tweak_lib = injector;
        if (daemon_target) injected_daemon = daemon;
      }
    }
  }
  char host[path::kMax];
  std::string inject_libs;
  const int fd = record_exec_image(path_buf, host, &inject_libs, tweak_lib != nullptr, injected_daemon);
  const char* resolved = g_exe_path;
  if (tweak_lib) {
    bool inherited = false;
    for (int i = 0; i < nenv; ++i) {
      std::string_view entry(envp[i]);
      if (!entry.starts_with("DYLD_INSERT_LIBRARIES=")) continue;
      entry.remove_prefix(22);
      while (!entry.empty()) {
        const size_t split = entry.find(':');
        if (entry.substr(0, split) == tweak_lib) inherited = true;
        if (split == std::string_view::npos) break;
        entry.remove_prefix(split + 1);
      }
    }
    if (!inherited) {
      if (!inject_libs.empty()) inject_libs += ':';
      inject_libs += tweak_lib;
    }
  }
  ipc::set_reclaim_buffer(0, 0);
  {
    // The host thread name shows the guest program in ps/top (15 characters).
    const char* base = strrchr(resolved, '/');
    prctl(PR_SET_NAME, base ? base + 1 : resolved, 0, 0, 0);
    log_program(base ? base + 1 : resolved);
  }

  if (trace_boot_proc(resolved)) {
    const char* b = strrchr(resolved, '/');
    if (!b || strcmp(b + 1, "xpcproxy") != 0)
      logf("ikernel: start pid %d %s", self().pid, b ? b + 1 : resolved);
  }
  ILOG(kLoad, "exec %s: fd0 %s", resolved, fcntl(0, F_GETFD) >= 0 ? "open" : "closed");
  bsd_aio::reset();
  iosurface::reset();
  gpu::reset();
  loader::reset_and_map_shared_cache(loader::shared_cache_dir());
  commpage::install();
  loader::Image exe;
  const bool video = g_bili_profile && identity::phone() && std::string_view(resolved).ends_with(".app/bili-universal");
  if (int e = fd < 0 ? -fd : loader::map_executable(fd, host, resolved, &exe, video)) {
    logf("ikernel: cannot load %s: errno %d", resolved, e);
    on_exit(127 << 8);
    _exit(127);
  }
  // The Sandbox policy puts a program into a sandbox as it is entered when its signature
  // names a profile, or when it is an app (those run in containers; see may_fork). "temporary-sandbox"
  // is the profile of daemons that have none of their own yet: it restricts nothing, and
  // such a process does not count as sandboxed (LaunchServices lets it map its database).
  static const char* const kProfileKeys[] = {"com.apple.private.sandbox.profile:embedded",
                                             "com.apple.private.sandbox.profile", "seatbelt-profiles"};
  bool profile = strstr(resolved, kAppsDir) != nullptr;
  char value[128];
  for (const char* key : kProfileKeys)
    if (trap::entitlement(resolved, key, value, sizeof value) && strcmp(value, "temporary-sandbox")) profile = true;
  if (trap::entitlement(resolved, "com.apple.private.security.container-required", value, sizeof value)) profile = true;
  if (profile) set_sandboxed();
  probes_enable(only_matches(resolved));
  ThreadHost* th = current_thread();
  if (!th) th = thread_prepare();
  begin_call_writeback(th);  // retire the old image's frame before publishing the new port
  th->host_tid = static_cast<int32_t>(gettid());
  if (th->thread_port && ipc::kobject_of(th->thread_port) == mig::Kobj::kThread) {
    ipc::kobject_destroy(th->thread_port);
    ipc::port_deallocate(th->thread_port);
  }
  th->thread_port = ipc::kobject_port(mig::Kobj::kThread, 0);
  th->reply_port = 0;
  // An execve's call does not return to the old image: the thread is in no call.
  th->in_call = nullptr;
  th->suspend_count = 0;
  th->stopped = 0;
  guest_signals_on_exec(th);

  uint64_t lo, hi, sp;
  {
    // Only after mapping do we know which file and slice will actually run.
    // Filter the full snapshot, including entries inherited across another exec.
    std::vector<const char*> filtered;
    const char* const* active = envp;
    std::vector<std::string> injected_strings;
    std::vector<const char*> injected_env;
    if (!inject_libs.empty()) {
      const char* b = strrchr(resolved, '/');
      logf("ikernel: dyld-inject pid=%d (%s) -> %s", self().pid, b ? b + 1 : resolved, inject_libs.c_str());
      size_t nenv = 0;
      while (envp && envp[nenv]) ++nenv;
      injected_strings.reserve(nenv + 1);
      injected_env.reserve(nenv + 5);
      bool merged = false;
      for (size_t i = 0; i < nenv; ++i) {
        if (!strncmp(envp[i], "DYLD_INSERT_LIBRARIES=", 22)) {
          injected_strings.push_back("DYLD_INSERT_LIBRARIES=" + inject_libs + ":" + (envp[i] + 22));
          injected_env.push_back(injected_strings.back().c_str());
          merged = true;
        } else {
          injected_env.push_back(envp[i]);
        }
      }
      if (!merged) {
        injected_strings.push_back("DYLD_INSERT_LIBRARIES=" + inject_libs);
        injected_env.push_back(injected_strings.back().c_str());
      }
      if (inject_libs.find("libhakios-store.dylib") != std::string::npos) {
        injected_env.push_back("HAKIOS_GRANT_ACCOUNT_ACCESS=1");
        injected_env.push_back("HAKIOS_BYPASS_ACCOUNT_FILTER=1");
        injected_env.push_back("HAKIOS_FEED_LOCAL_ACCOUNT=1");
      }
      injected_env.push_back(nullptr);
      active = injected_env.data();
    }
    if (g_bili_profile)
      active = panel::bili_profile(g_bili_profile, path::root(), resolved, active, identity::phone(),
                                   g_image_fd, exe, filtered);
    sp = loader::build_stack(exe, resolved, argc, argv, active, &lo, &hi, th->thread_port);
  }
  loader::Image dyld;
  if (int e = loader::map_dylinker("/usr/lib/dyld", &dyld)) fatal("cannot load dyld: errno %d", e);

  {
    shm::Hold h(g->lock);
    self().dyld = {dyld.all_image_info_addr, dyld.all_image_info_size, false};
  }

  // posix_spawn with START_SUSPENDED: hold until task_resume/pid_resume.
  while (true) {
    uint32_t seq = self().suspend_seq.load();
    if (__atomic_load_n(&self().suspend_count, __ATOMIC_ACQUIRE) <= 0) break;
    shm::wait(&self().suspend_seq, seq, -1);
  }

  ILOG(kLoad, "exec %s: dyld %#llx sp %#llx", resolved, (unsigned long long)dyld.entry,
       (unsigned long long)sp);
  threads::GuestRegs r{};
  r.pc = dyld.entry;
  r.sp = sp;
  idroid_enter_guest_regs(&r.x[0]);
}

// The host thread that ends this process, 0 while it lives. What on_exit() takes apart, the other
// threads still use until the host has ended them: a wait of theirs would return that its semaphore
// is gone, and libdispatch ends on a breakpoint of its own then, so that the log showed that crash
// in place of the process's own end, or the parent was told of a signal for an exit. On XNU none
// of them gets back to its program once exit() has begun.
static std::atomic<int> g_ending{0};

void stay_if_ending() {
  const int by = g_ending.load(std::memory_order_acquire);
  if (by == 0 || by == gettid()) return;
  while (true) pause();  // (until the host ends the process)
}

void note_tweak_culprit(const char* dylib_name, bool from_backtrace) {
  if (!g || !dylib_name || !dylib_name[0]) return;
  if (!self().tweak_injected ||
      strcmp(self().path, "/System/Library/CoreServices/SpringBoard.app/SpringBoard") != 0)
    return;
  shm::Hold h(g->lock);
  if (g->sb_culprit_exact && !from_backtrace) return;
  snprintf(g->sb_culprit, sizeof g->sb_culprit, "%s", dylib_name);
  g->sb_culprit_exact = from_backtrace;
}

void on_exit(int status) {
  int none = 0;
  if (!g_ending.compare_exchange_strong(none, gettid(), std::memory_order_acq_rel)) stay_if_ending();
  if (g) {
    const char* exit_base = strrchr(self().path, '/');
    if (self().pid == 1 || log_on(Log::kLoad) || trace_boot_proc(self().path))
      logf("ikernel: pid %d (%s) exits, status %#x", self().pid, exit_base ? exit_base + 1 : self().path, status);
    if (Table::TweakDaemon* daemon =
            self().tweak_injected && self().tweak_daemon ? &g->tweak_daemons[self().tweak_daemon - 1] : nullptr) {
      // launchd starts a crashed daemon again; one that crashes with tweaks every time
      // would keep whatever waits for it waiting.
      int sig = status & 0x7f;
      if (sig == 4 || sig == 5 || sig == 6 || sig == 10 || sig == 11) {
        uint32_t n = daemon->crashes.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (n <= kTweakDaemonCrashes)
          logf("ikernel: %s crashed on signal %d with tweaks (%u/%u)%s", daemon->name, sig, n, kTweakDaemonCrashes,
               n == kTweakDaemonCrashes ? "; it starts without them until the next boot" : "");
      }
    }
    if (self().tweak_injected &&
        strcmp(self().path, "/System/Library/CoreServices/SpringBoard.app/SpringBoard") == 0) {
      int sig = status & 0x7f;
      if (sig == 4 || sig == 5 || sig == 6 || sig == 10 || sig == 11) {
        const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
        const int64_t started = g->sb_last_exec_ns.load(std::memory_order_acquire);
        if (started > 0 && now_ns - started < 60LL * 1000000000LL) {
          uint32_t n = g->sb_tweak_crashes.fetch_add(1, std::memory_order_acq_rel) + 1;
          logf("ikernel: SpringBoard crashed on signal %d with tweaks (%u/2 before safe mode)",
               sig, n);
        } else {
          g->sb_tweak_crashes.store(0, std::memory_order_release);
          shm::Hold h(g->lock);
          g->sb_culprit[0] = 0;
          g->sb_culprit_exact = false;
        }
      } else if (status == 0) {
        g->sb_tweak_crashes.store(0, std::memory_order_release);
        shm::Hold h(g->lock);
        g->sb_culprit[0] = 0;
        g->sb_culprit_exact = false;
      }
    }
    {
      shm::Hold h(g->lock);
      self().status = status;
      self().exited = true;  // its task slot may be reused; the entry waits for the reaper
      if (Proc* parent = by_pid(self().ppid))
        __atomic_store_n(&parent->child_exited, 1, __ATOMIC_RELEASE);
    }
    shm::wake_all(&g->events);
    torch::on_process_exit();
    ipc::task_destroy(self().task, self().pid);
    {
      shm::Hold h(g->lock);
      self().task_gone = true;
    }
  }
  // Drain sibling threads off shared locks right before _exit() ends the host process.
  // Running this last avoids inverting against process-local locks taken above (such as
  // torch::on_process_exit or fileport::port_gone).
  shm::quiesce_others();
}

// Host memory pressure as the guest's memorystatus level (kern.memorystatus_level,
// memorystatus_get_level): XNU exposes available memory as a percentage of total memory
// (0..100, falling as pressure rises; the base answered a constant 80). iOS sheds processes
// itself when memory runs out, lowest priority first; ikernel has no memorystatus daemon,
// and until now the first thing to die under Android pressure was the panel app whole
// (LMK-killed, every guest process in it). So pid 1, from poll_children, watches the host's
// MemAvailable and under pressure kills restartable guest processes: on-demand extensions
// (widget and poster .appex processes, which launchd starts again when asked) below 12%,
// and non-core system daemons below 6%. Core daemons (including iDroid's own installer and
// DNS daemons), active camera capture, and foreground apps are never shed.
MemoryPressure memory_pressure() {
  return g ? g->pressure.load() : MemoryPressure{80, false};
}

bool host_mem_available_bytes(uint64_t* out) {
  if (!out) return false;
  long avail_kb = 0, free_kb = 0;
  bool have_avail = false, have_free = false;
  if (FILE* f = fopen("/proc/meminfo", "re")) {
    char line[128];
    while (fgets(line, sizeof line, f)) {
      if (sscanf(line, "MemAvailable: %ld", &avail_kb) == 1) {
        have_avail = true;
        break;
      }
      if (sscanf(line, "MemFree: %ld", &free_kb) == 1) have_free = true;
    }
    fclose(f);
  }
  if (have_avail) {
    *out = avail_kb > 0 ? static_cast<uint64_t>(avail_kb) * 1024ull : 0;
    return true;
  }
  if (have_free) {
    *out = free_kb > 0 ? static_cast<uint64_t>(free_kb) * 1024ull : 0;
    return true;
  }
  struct sysinfo si{};
  if (sysinfo(&si) == 0) {
    *out = static_cast<uint64_t>(si.freeram) * si.mem_unit;
    return true;
  }
  return false;
}

bool is_protected_daemon(const char* path) {
  if (!path || !*path) return false;
  static constexpr std::string_view kProtectedPaths[] = {
      "/usr/libexec/idroid-installd",
      "/usr/libexec/idroid-dns",
      "/usr/libexec/cameracaptured",
  };
  const std::string_view p(path);
  for (std::string_view prot : kProtectedPaths)
    if (p == prot) return true;
  // Core system daemons matching fwprep's launchdCoreKeepLabels and macCoreDaemons sets,
  // matched by full executable basename rather than 16-byte truncated p.comm (which would
  // truncate containermanagerd, iconservicesagent, MobileFileIntegrity, etc.).
  const size_t slash = p.rfind('/');
  const std::string_view base = slash == std::string_view::npos ? p : p.substr(slash + 1);
  static constexpr std::string_view kCore[] = {
      "launchd",              "SpringBoard",         "backboardd",       "runningboardd",
      "configd",              "logd",                "tccd",             "securityd",
      "notifyd",              "distnoted",           "fseventsd",        "containermanagerd",
      "cfprefsd",             "lsd",                 "trustd",           "timed",
      "powerd",               "powerexceptionsd",    "UserEventAgent",   "mDNSResponder",
      "audiomxd",             "iconservicesagent",   "pkd",              "fontservicesd",
      "keybagd",              "usermanagerd",        "MobileFileIntegrity", "apfs_iosd",
      "syslogd",              "bluetoothd",          "wifid",            "WirelessRadioManager",
      "PerfPowerServices",    "seld",                "aonsensed",        "dhcp6d",
      "sntpd",                "ClarityBoard",        "checkerboard",     "idroid-installd",
      "idroid-dns",           "cameracaptured",
      // macOS core session, input, display, directory, and sandbox daemons.
      "WindowServer",         "hidd",                "opendirectoryd",   "diskarbitrationd",
      "logind",               "loginwindow",         "coreaudiod",       "iconservicesd",
      "launchservicesd",      "coreservicesd",       "secinitd",         "coreauthd",
      "amfid",                "pboard",              "xpcproxy",
  };
  for (std::string_view k : kCore)
    if (base == k) return true;
  return false;
}

namespace {

bool is_webkit_helper(std::string_view gp) {
  return gp.find("com.apple.WebKit.WebContent") != std::string_view::npos ||
         gp.find("com.apple.WebKit.Networking") != std::string_view::npos ||
         gp.find("com.apple.WebKit.GPU") != std::string_view::npos;
}

void shed_under_pressure() {
  static std::atomic<int64_t> last_ns{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  // Claim this second's look only when actually taking it: poll_children runs on every
  // process event, and stamping the time on every call would push the next look out forever
  // exactly while events churn.
  int64_t last = last_ns.load();
  if (now - last < 1000000000LL) return;
  // Only guest pid 1 uses this scratch space. A slow pass can outlive
  // its time slot. Do not let a second poller race the snapshot or cooldowns.
  static std::mutex scan;
  std::unique_lock guard(scan, std::try_to_lock);
  if (!guard || !last_ns.compare_exchange_strong(last, now)) return;

  long total_kb = 0, avail_kb = -1;
  if (FILE* f = fopen("/proc/meminfo", "r")) {
    char line[128];
    while (fgets(line, sizeof line, f)) {
      if (sscanf(line, "MemTotal: %ld", &total_kb) == 1) continue;
      if (sscanf(line, "MemAvailable: %ld", &avail_kb) == 1) break;
    }
    fclose(f);
  }
  const auto pressure = memory_pressure().sample(total_kb, avail_kb);
  g->pressure.store(pressure);
  if (pressure.incomplete || pressure.level >= 12) return;
  const bool severe = pressure.level < 6;

  struct Victim {
    int32_t pid;
    int32_t host;
    int tier;
    char path[256];
  };
  static Victim victims[kMaxProcs];
  int n = 0;
  {
    shm::Hold h(g->lock);
    for (auto& p : allocated_procs()) {
      if (!p.used || p.exited || p.host_pid <= 0 || p.pid == 1) continue;
      const std::string_view gp(p.path);
      int tier;
      if (gp.find(".appex/") != std::string_view::npos) {
        if (is_webkit_helper(gp)) {
          if (!severe) continue;
          tier = 1;  // active WebKit helper: only shed under severe memory pressure
        } else {
          tier = 0;  // on-demand extension: shed first, restarted when asked again
        }
      } else if (severe && !is_protected_daemon(p.path) &&
               gp.find(".app/") == std::string_view::npos &&
               (gp.starts_with("/usr/libexec/") || gp.starts_with("/System/Library/")))
        tier = 1;  // a non-core system daemon binary, never an app or protected daemon
      else
        continue;
      victims[n].pid = p.pid;
      victims[n].host = p.host_pid;
      victims[n].tier = tier;
      snprintf(victims[n].path, sizeof victims[n].path, "%s", p.path);
      ++n;
    }
  }
  // A batch a tick, lowest tier first. Shed processes come back (chronod respawns a shed
  // widget extension), so not the same path twice in 20 s: re-killing it each second is churn,
  // not relief. Capacity 512 (> 20 s * 16 severe kills/s = 320), only expired slots reused,
  // and entries are recorded only after a successful kill.
  constexpr int kCooldownCap = 512;
  constexpr int64_t kCooldownNs = 20000000000LL;
  static struct {
    uint64_t hash;
    int64_t at_ns;
  } shed[kCooldownCap];
  const int budget = severe ? 16 : 8;
  int killed = 0;
  for (int tier = 0; tier <= 1 && killed < budget; ++tier) {
    for (int i = 0; i < n && killed < budget; ++i) {
      if (victims[i].tier != tier) continue;
      uint64_t vh = 1469598103934665603ull;
      for (const char* s = victims[i].path; *s; ++s) {
        vh ^= static_cast<uint8_t>(*s);
        vh *= 1099511628211ull;
      }
      if (vh == 0) vh = 1;
      bool recent = false;
      int free_slot = -1;
      for (int j = 0; j < kCooldownCap; ++j) {
        if (shed[j].hash == vh && now - shed[j].at_ns < kCooldownNs) {
          recent = true;
          break;
        }
        if (free_slot < 0 && (shed[j].hash == 0 || now - shed[j].at_ns >= kCooldownNs))
          free_slot = j;
      }
      if (recent) continue;
      if (::kill(victims[i].host, SIGKILL) != 0) continue;
      ++killed;
      if (free_slot >= 0) {
        shed[free_slot].hash = vh;
        shed[free_slot].at_ns = now;
      }
      logf("ikernel: jetsam: pid %d (%s, host %d) shed at memory level %d (available %ld of %ld kB)",
           victims[i].pid, victims[i].path, victims[i].host, pressure.level, avail_kb, total_kb);
    }
  }
}

}  // namespace

// A process that is killed (SIGKILL from another guest, from Android, a crash inside the
// kernel) never gets to say so. Its parent finds out here: called from time to time in
// every process that has children, it marks those that have died exited (EVFILT_PROC
// then tells the guest, which reaps them) and ends their tasks. Returns whether this
// process has children that run.
bool poll_children() {
  struct Child { int slot; pid_t host; int32_t pid; };
  static thread_local Child kids[kMaxProcs];
  int n = 0;
  {
    shm::Hold h(g->lock);
    for (int k = 0, end = g->proc_hi.load(std::memory_order_relaxed); k < end; ++k) {
      Proc& p = g->procs[k];
      if (!p.used || p.exited || p.ppid != self().pid || p.host_pid <= 0) continue;
      kids[n++] = {k, p.host_pid, p.pid};
    }
  }
  bool running = false;
  for (int i = 0; i < n; ++i) {
    siginfo_t si{};
    // WNOWAIT: the guest's wait4 collects it.
    if (waitid(P_PID, static_cast<id_t>(kids[i].host), &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid == 0) {
      running = true;
      continue;
    }
    int task = -1;
    {
      shm::Hold h(g->lock);
      Proc& p = g->procs[kids[i].slot];
      if (!p.used || p.exited || p.pid != kids[i].pid || p.host_pid != kids[i].host) continue;
      // It ended without saying so: by a signal of the host's (the guest's own faults and
      // exits are reported by the process itself).
      logf("ikernel: pid %d (%s, host %d) ended without notice: %s %d", p.pid, p.path, kids[i].host,
           si.si_code == CLD_EXITED ? "exit status" : "host signal", si.si_status);
      p.status = si.si_code == CLD_EXITED ? (si.si_status & 0xff) << 8 : linux_signal_to_darwin(si.si_status) & 0x7f;
      p.exited = true;
      task = take_task(p);
    }
    if (task >= 0) ipc::task_destroy(task, kids[i].pid);
    torch::release_process(static_cast<int32_t>(kids[i].host));
    shm::wake_all(&g->events);
  }
  if (self().pid == 1) shed_under_pressure();
  return running;
}

// The watcher takes the kevent lock, whose owner can be reading the process table.
static void publish_child(int pslot, int32_t pid, pid_t host) {
  bool live;
  {
    shm::Hold h(g->lock);
    Proc& p = g->procs[pslot];
    // A fast child may already have been reaped. Still report the fork,
    // but never update a reused slot.
    live = p.used && p.pid == pid;
    if (live) p.host_pid = host;
    self().forks++;
  }
  // A watcher that sees only a reserved slot can sleep indefinitely. Send
  // the single NOTE_FORK wake once poll_children can see the host pid.
  shm::wake_all(&g->events);
  if (live) kevent::watch_processes();
}

// posix_spawn(pid_t* pid, const char* path, struct _posix_spawn_args_desc* adesc,
//             char** argv, char** envp)
trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a) {
  char hpath[path::kMax], canonical[path::kMax];
  const char* gpath = reinterpret_cast<const char*>(a[1]);
  char owned_path[path::kMax];
  std::vector<uint8_t> owned_actions;
  uint64_t file_actions = a[2] ? reinterpret_cast<const uint64_t*>(a[2])[3] : 0;
  if (g_sileo_enabled) {
    if (snprintf(owned_path, sizeof owned_path, "%s", gpath) >= static_cast<int>(sizeof owned_path))
      return trap::Sys::fail(d::ENAMETOOLONG_);
    gpath = owned_path;
    if (file_actions) {
      int count = 0;
      memcpy(&count, reinterpret_cast<const uint8_t*>(file_actions) + 4, 4);
      if (count < 0 || count > 256) return trap::Sys::fail(d::EINVAL_);
      owned_actions.resize(8 + static_cast<size_t>(count) * 1040);
      memcpy(owned_actions.data(), reinterpret_cast<const void*>(file_actions), owned_actions.size());
      // The copied header cannot enlarge the extent we validated above.
      memcpy(owned_actions.data() + 4, &count, sizeof count);
      file_actions = reinterpret_cast<uint64_t>(owned_actions.data());
    }
  }
  bool resolved = false;
  char child_cwd[path::kMax];
  const char* lookup_cwd = nullptr;
  // Resolve the admission check against the same effective CHDIR actions the
  // child will apply. This never changes the parent's process/thread cwd.
  if (g_sileo_enabled && a[2] && gpath[0] != '/') {
    const uint64_t actions = file_actions;
    if (actions) {
      snprintf(child_cwd, sizeof child_cwd, "%s", path::cwd());
      int count = 0;
      memcpy(&count, reinterpret_cast<const uint8_t*>(actions) + 4, 4);
      for (int i = 0; i < count && i < 256; ++i) {
        const uint8_t* action = reinterpret_cast<const uint8_t*>(actions) + 8 + i * 1040;
        int type = 0;
        memcpy(&type, action, 4);
        if (type != 5) continue;
        char host_dir[path::kMax], guest_dir[path::kMax];
        if (int e = path::resolve(reinterpret_cast<const char*>(action + 8), true,
                                  host_dir, guest_dir, child_cwd)) return trap::Sys::fail(e);
        struct stat st;
        if (stat(host_dir, &st)) return trap::Sys::fail(d::err(errno));
        if (!S_ISDIR(st.st_mode)) return trap::Sys::fail(d::ENOTDIR_);
        if (access(host_dir, X_OK)) return trap::Sys::fail(d::err(errno));
        snprintf(child_cwd, sizeof child_cwd, "%s", guest_dir);
        lookup_cwd = child_cwd;
      }
    }
  }
  bool rootless_spawn = false;
  if (!may_fork()) {
    // Asked before the program is looked for, as XNU makes the process first. With SETEXEC
    // (psa_flags, as below) no process is made.
    const uint64_t attr = a[2] ? reinterpret_cast<const uint64_t*>(a[2])[1] : 0;
    short psa_flags = 0;
    if (attr) memcpy(&psa_flags, reinterpret_cast<void*>(attr), 2);
    if (!(psa_flags & 0x40)) {
      // With Sileo support enabled, a container app such as a terminal may
      // posix_spawn a jailbreak binary under /var/jb (NewTerm's shell lives
      // there, and without this it surfaces as "Exec format error").
      // fork() itself stays denied for container apps, as apps probe for
      // that failure. For an executable script this authorizes the script
      // and its declared executable interpreter, without changing credentials.
      bool jb_spawn = false;
      if (g_sileo_enabled && path::resolve(gpath, true, hpath, canonical, lookup_cwd) == 0) {
        resolved = true;
        jb_spawn = !strncmp(canonical, "/var/jb/", 8) ||
                   !strncmp(canonical, "/private/var/jb/", 16);
      }
      if (!jb_spawn) return trap::Sys::fail(d::EPERM_);
      rootless_spawn = true;
    }
  }
  if (!resolved) {
    if (int e = path::resolve(gpath, true, hpath, canonical, lookup_cwd)) return trap::Sys::fail(e);
  }
  if (access(hpath, X_OK) != 0) return trap::Sys::fail(d::err(errno));

  short flags = 0;
  uint64_t fa = 0, pa = 0;
  uint32_t sigdefault = 0;
  uint32_t sigmask = 0;
  int32_t spawn_pgroup = 0;
  uint32_t persona[4] = {};
  bool have_persona = false;
  uint64_t spawn_coal[2] = {};
  bool spawn_sandbox = false;
  char spawn_container[512] = {};
  if (a[2]) {
    const uint64_t* desc = reinterpret_cast<const uint64_t*>(a[2]);
    uint64_t attr = desc[1];
    fa = file_actions;
    pa = desc[5];
    if (desc[8] >= 48 && desc[9] && vm::range_in_guest(desc[9], 48)) {
      // _posix_spawn_coalition_info: two 24-byte entries (resource, jetsam), psci_id at +0.
      const uint8_t* ci = reinterpret_cast<const uint8_t*>(desc[9]);
      memcpy(&spawn_coal[0], ci, 8);
      memcpy(&spawn_coal[1], ci + 24, 8);
    }
    if (desc[6] >= 8 && desc[7] && !identity::mac()) {
      // _posix_spawn_mac_policy_extensions: {alloc, count, {policy name[128], data, length}...}.
      // Data for the "Sandbox" policy is sandbox_spawnattrs_t: container length at +0x0c and
      // null-terminated container path at +0x50 (_sandbox_spawnattrs_setcontainer).
      // On macOS, Seatbelt profiles live as .sb files compiled in user space (secinitd /
      // libsandbox) rather than built-in kernel profiles applied at exec; skipping
      // sandbox_spawnattrs_t lets secinitd + user containermanagerd assign the user's
      // container and apply App Sandbox after exec.
      const uint8_t* mx = reinterpret_cast<const uint8_t*>(desc[7]);
      int32_t count;
      memcpy(&count, mx + 4, 4);
      for (int32_t i = 0; i < count && 8 + (i + 1) * 144ull <= desc[6]; ++i) {
        const uint8_t* ent = mx + 8 + i * 144ull;
        if (!strncmp(reinterpret_cast<const char*>(ent), "Sandbox", 128)) {
          spawn_sandbox = true;
          uint64_t sdata = 0, slen = 0;
          memcpy(&sdata, ent + 128, 8);
          memcpy(&slen, ent + 136, 8);
          if (sdata && slen > 0x50 && vm::range_in_guest(sdata, 0x51)) {
            uint32_t clen = 0;
            memcpy(&clen, reinterpret_cast<const void*>(sdata + 0x0c), 4);
            if (clen > 0 && clen < sizeof(spawn_container) && 0x50ull + clen <= slen &&
                vm::range_in_guest(sdata + 0x50, clen)) {
              memcpy(spawn_container, reinterpret_cast<const void*>(sdata + 0x50), clen);
              spawn_container[clen] = 0;
            } else {
              const char* cp = reinterpret_cast<const char*>(sdata + 0x50);
              if (cp[0] == '/') {
                uint64_t maxn = slen - 0x50;
                if (maxn >= sizeof(spawn_container)) maxn = sizeof(spawn_container) - 1;
                size_t n = strnlen(cp, static_cast<size_t>(maxn));
                memcpy(spawn_container, cp, n);
                spawn_container[n] = 0;
              }
            }
          }
        }
      }
    }
    if (desc[10] >= 16 && desc[11]) {
      // _posix_spawn_persona_info: id, flags, uid, gid, ...
      memcpy(persona, reinterpret_cast<void*>(desc[11]), 16);
      have_persona = true;
      ILOG(kLoad, "posix_spawn %s: persona id %u flags %#x uid %u gid %u", gpath, persona[0], persona[1],
           persona[2], persona[3]);
    }
    if (attr) {
      // Darwin _posix_spawnattr: psa_flags (+0), psa_sigdefault (+4), psa_sigmask (+8), psa_pgroup (+12).
      memcpy(&flags, reinterpret_cast<void*>(attr), 2);
      memcpy(&sigdefault, reinterpret_cast<uint8_t*>(attr) + 4, 4);
      memcpy(&sigmask, reinterpret_cast<uint8_t*>(attr) + 8, 4);
      memcpy(&spawn_pgroup, reinterpret_cast<uint8_t*>(attr) + 12, 4);
    }
  }
  // This exception grants execution of package tools, not a persona transition.
  if (rootless_spawn && have_persona) return trap::Sys::fail(d::EPERM_);
  bool setexec = flags & 0x40;
  const bool want_setpgroup = (flags & 0x02) && !(flags & 0x400);
  if (want_setpgroup) {
    if (spawn_pgroup < 0) return trap::Sys::fail(d::EINVAL_);
    if (setexec) {
      // XNU ends the process when SETEXEC cannot set the group (tests/abi/spawn_group.c).
      // Check before changing credentials, ports or files, and never enter the new image.
      if (proc::setpgid(0, spawn_pgroup).err) trap::guest_crashed(SIGKILL);
    } else if (spawn_pgroup > 0) {
      shm::Hold h(g->lock);
      int32_t self_sid = self().sid ? self().sid : kProcessGroup;
      bool found = false;
      for (const auto& p : allocated_procs()) {
        if (p.used && !p.exited && p.pgid == spawn_pgroup &&
            (p.sid ? p.sid : kProcessGroup) == self_sid && p.host_pgid > 0) {
          found = true;
          break;
        }
      }
      if (!found) {
        Proc* leader = by_pid(spawn_pgroup);
        if (leader && !leader->exited &&
            (leader->sid ? leader->sid : kProcessGroup) == self_sid && leader->host_pid > 0)
          found = true;
      }
      if (!found) return trap::Sys::fail(d::EPERM_);
    }
  }
  char** argv = copy_strings(a[3]);
  // A relative spawn with a CHDIR/FCHDIR file action resolves in the child's new cwd at
  // exec_image, so keep the caller path here instead of using the parent cwd's resolution.
  bool spawn_has_chdir = false;
  if (fa && gpath[0] != '/') {
    int count = 0;
    memcpy(&count, reinterpret_cast<uint8_t*>(fa) + 4, 4);
    for (int i = 0; i < count && i < 256; ++i) {
      int type = 0;
      memcpy(&type, reinterpret_cast<uint8_t*>(fa) + 8 + i * 1040, 4);
      if (type == 5 || type == 6) {
        spawn_has_chdir = true;
        break;
      }
    }
  }
  const char* spawn_path = g_sileo_enabled ? canonical : (spawn_has_chdir ? gpath : canonical);
  char** append;
  char** envp = copy_strings(a[4], &append);
  // Publish the caller's fallback while the child is starting. The configured
  // environment is selected only after file actions, so it may refine this.
  const char* initial_container = spawn_home(spawn_container, envp);
  auto finish = [&](trap::Sys result) {
    for (char** s = argv; *s; ++s) free(*s);
    for (char** s = envp; *s; ++s) free(*s);
    free(argv);
    free(envp);
    return result;
  };
  PreparedScript prepared;
  if (int e = prepare_script(spawn_path, argv, prepared, lookup_cwd)) return finish(trap::Sys::fail(e));

  int32_t pid;
  int slot;   // the child's task
  int pslot;  // its process table slot
  if (setexec) {
    pid = self().pid;
    slot = self().task;
    pslot = g_self;
    if (have_persona) {
      shm::Hold h(g->lock);
      adopt_persona(self(), persona);
    }
    if (spawn_sandbox) self().sandboxed = true;
    if (initial_container) {
      shm::Hold h(g->lock);
      snprintf(self().container, sizeof self().container, "%s", initial_container);
    }
  } else {
    if (guest_sigchld_autoreap()) reap_auto_reaped_children();
    shm::Hold h(g->lock);
    pslot = -1;
    for (int k = 0; k < kMaxProcs; ++k)
      if (!g->procs[k].used) { pslot = k; break; }
    if (pslot < 0) return trap::Sys::fail(d::EAGAIN_);
    pid = g->next_pid++;
    slot = ipc::task_create_for_spawn(pid, self().task);
    if (slot < 0) return trap::Sys::fail(d::EAGAIN_);
    Proc& p = new_child(pslot);
    p.pid = pid;
    p.ppid = self().pid;
    p.pgid = self().pgid ? self().pgid : kProcessGroup;
    p.sid = self().sid ? self().sid : kProcessGroup;
    p.host_pgid = self().host_pgid;
    p.cred = self().cred;
    p.persona = self().persona;
    p.asid = self().asid ? self().asid : 100000;
    p.coalition_id[0] = spawn_coal[0] ? spawn_coal[0] : (self().coalition_id[0] ? self().coalition_id[0] : 1);
    p.coalition_id[1] = spawn_coal[1] ? spawn_coal[1] : (self().coalition_id[1] ? self().coalition_id[1] : 2);
    p.start_abstime = commpage::absolute_time();
    const char* cur_cwd = path::cwd();
    snprintf(p.cwd, sizeof p.cwd, "%s", (cur_cwd && cur_cwd[0]) ? cur_cwd : "/");
    p.sandboxed = self().sandboxed || spawn_sandbox;
    if (initial_container) snprintf(p.container, sizeof p.container, "%s", initial_container);
    else memcpy(p.container, self().container, sizeof p.container);
    if (have_persona) adopt_persona(p, persona);
    p.task = slot;
    p.suspend_count = (flags & 0x80) ? 1 : 0;  // POSIX_SPAWN_START_SUSPENDED
    snprintf(p.path, sizeof p.path, "%s", spawn_path);
    set_comm(p, spawn_path);
  }

  // Port actions: special ports for the child (TASK_BOOTSTRAP_PORT, ...).
  if (pa) {
    int count;
    memcpy(&count, reinterpret_cast<uint8_t*>(pa) + 4, 4);
    for (int i = 0; i < count && i < 4096; ++i) {  // a job with many services has hundreds (watch ports)
      const uint8_t* act = reinterpret_cast<const uint8_t*>(pa) + 8 + i * 24;
      int type, which;
      uint32_t port;
      memcpy(&type, act, 4);
      memcpy(&port, act + 8, 4);
      memcpy(&which, act + 20, 4);
      ILOG(kLoad, "posix_spawn %s: port action type %d port %#x which %d", gpath, type, port, which);
      if (type == 0) ipc::special_port_set(slot, which, port);          // PSPA_SPECIAL
      else if (type == 2) {                                             // PSPA_AU_SESSION
        uint64_t asid = 0;
        shm::Hold h(g->lock);
        if (ipc::kobject_of(port, &asid) == mig::Kobj::kAuditSession && asid)
          g->procs[pslot].asid = static_cast<int32_t>(asid);
      } else if (type == 4) ipc::registered_set(slot, which, port);     // PSPA_REGISTERED_PORTS
      else ILOG(kMissing, "posix_spawn port action type %d", type);
    }
  }

  pid_t host = setexec ? 0 : fork_guest();
  if (host < 0) {
    int e = errno;
    discard_child(pslot, slot, pid, 0);
    return finish(trap::Sys::fail(d::err(e)));
  }
  if (host > 0) {
    publish_child(pslot, pid, host);
    if (want_setpgroup) {
      trap::Sys pr = proc::setpgid(pid, spawn_pgroup);
      if (pr.err) {
        int32_t want_pgid = spawn_pgroup ? spawn_pgroup : pid;
        if (proc::pgid_of(pid) != want_pgid) {
          ::kill(host, SIGKILL);
          int st = 0;
          while (waitpid(host, &st, 0) < 0 && errno == EINTR) {}
          discard_child(pslot, slot, pid, host);
          return finish(pr);
        }
      }
    }
    if (a[0]) memcpy(reinterpret_cast<void*>(a[0]), &pid, 4);
    ILOG(kTrap, "  posix_spawn %s -> pid %d (host %d, task %d)", gpath, pid, host, slot);
    return finish(trap::Sys::ok());
  }

  // Child (or exec in place).
  if (!setexec) {
    g_self = pslot;
    {
      shm::Hold h(g->lock);
      g->procs[pslot].host_pid = getpid();
    }
    ipc::become_task(slot);
    threads::reset_after_fork();
    g_ending.store(0, std::memory_order_relaxed);  // (another thread of the parent's may have begun to end it)
    kevent::reset_after_fork();
    gpu::reset_after_fork();
    iosurface::reset_after_fork();
    iokit::reset_after_fork();
    // Spawn replaces the image and did not serialize with the parent's ring.
    vm::reset_reclaim_lock_after_fork();
    trap::reset_sync(/*forked=*/true);
    guest_signals_on_fork(current_thread());
    trap::necp_reset(trap::NecpReset::Spawn);
  }
  // SETEXEC has no fork_guest() to normalize the calling thread's cwd.
  if (setexec && g_sileo_enabled) path::fork_child();
  // File actions.
  bool keep[1025] = {};
  if (fa) {
    int count;
    memcpy(&count, reinterpret_cast<uint8_t*>(fa) + 4, 4);
    for (int i = 0; i < count && i < 256; ++i) {
      const uint8_t* act = reinterpret_cast<const uint8_t*>(fa) + 8 + i * 1040;
      int type, fd;
      memcpy(&type, act, 4);
      memcpy(&fd, act + 4, 4);
      if (type >= 0 && type <= 3 && (fileport::is_endpoint(fd) || is_image_fd(fd))) continue;
      if (type == 2) {
        int nfd;
        memcpy(&nfd, act + 8, 4);
        if (fileport::is_endpoint(nfd) || is_image_fd(nfd)) continue;
        if (nfd >= 0 && nfd < 1024) keep[nfd] = true;
      } else if (fd >= 0 && fd < 1024 && type != 1) keep[fd] = true;
      // POSIX_SPAWN_SETEXEC keeps this process's kevent state (no reset_after_fork): drop
      // the old socket or kqueue association on close or replacement.
      switch (type) {
        case 0: {  // OPEN
          int oflag;
          uint16_t mode;
          memcpy(&oflag, act + 8, 4);
          memcpy(&mode, act + 12, 2);
          char hp[path::kMax];
          const char* gpth = reinterpret_cast<const char*>(act + 14);
          if (path::resolve(gpth, !(oflag & (d::O_NOFOLLOW_ | d::O_SYMLINK_)), hp) == 0) {
            int lflags = d::open_flags_to_linux(oflag, hp);
            if (path::has_nofollow_prefix(gpth)) lflags |= O_NOFOLLOW;
            int nfd = open(hp, lflags, mode);
            if (nfd >= 0 && nfd != fd) {
              kevent::FdChange change(nfd, fd);
              if (dup2(nfd, fd) >= 0) {
                if (setexec) kevent::fd_gone(fd);
                trap::net_fd_closed(fd);
              }
              close(nfd);
            }
          }
          break;
        }
        case 1: {  // CLOSE
          kevent::FdChange change(-1, fd);
          if (setexec) kevent::fd_gone(fd);
          trap::net_fd_closed(fd);
          change.retired();
          close(fd);
          break;
        }
        case 2: {  // DUP2
          int nfd;
          memcpy(&nfd, act + 8, 4);
          kevent::FdChange change(fd, nfd);
          if (dup2(fd, nfd) >= 0 && fd != nfd) {
            if (setexec) kevent::fd_duplicated(fd, nfd);
            trap::net_fd_closed(nfd);
            trap::necp_duplicated(fd, nfd);
          }
          break;
        }
        case 3: { int fl = fcntl(fd, F_GETFD); if (fl >= 0) fcntl(fd, F_SETFD, fl & ~FD_CLOEXEC); break; }
        case 5:  // CHDIR
          if (path::chdir(reinterpret_cast<const char*>(act + 8)) == 0) set_cwd(path::process_cwd());
          break;
        default: ILOG(kMissing, "posix_spawn file action %d", type); break;
      }
    }
  }
  if (flags & 0x4000) {  // CLOEXEC_DEFAULT: descriptors no action named are closed
    trap::SpawnNetFds network;
    if (!setexec) network.snapshot();
    bool first = true;
    for (int fd = 0; fd < 1024; ++fd)
      if (!keep[fd] && fd != kLogFd) {
        // Only the fork child has reset queue aliases and has no competing
        // fd users. The first close also refreshes the cached nstat flag.
        if (!setexec) {
          if (first || network.contains(fd)) trap::net_fd_closed(fd);
          first = false;
          close(fd);
          continue;
        }
        kevent::FdChange change(-1, fd);
        kevent::fd_gone(fd);
        trap::net_fd_closed(fd);
        change.retired();
        close(fd);
      }
  }
  if (flags & 0x400) (void)proc::setsid();  // POSIX_SPAWN_SETSID
  else if (want_setpgroup && !setexec) (void)proc::setpgid(0, spawn_pgroup);  // also set by the parent
  if (flags & 0x04) {  // POSIX_SPAWN_SETSIGDEF: reset specified signals to SIG_DFL
    guest_signals_reset_default(sigdefault);
  }
  if (flags & 0x08) {  // POSIX_SPAWN_SETSIGMASK: apply signal mask
    guest_signals_set_mask(current_thread(), sigmask);
  }
  if (setexec) note_exec();
  trap::necp_reset(trap::NecpReset::Exec);
  enter_exec(prepared.path, prepared.argv.empty() ? argv : prepared.argv.data(), envp, append, spawn_container);
}

// fork(): the child is a copy of this process (the host's fork) with only the calling
// thread, as a new task with an empty port space that inherits the special ports.
// Returns the child's pid and 0 to the parent, and (anything, 1) to the child.
trap::Sys fork() {
  if (!may_fork()) return trap::Sys::fail(d::EPERM_);
  if (guest_sigchld_autoreap()) reap_auto_reaped_children();
  int32_t pid;
  int slot, pslot = -1;
  // Reclaim allocation publishes to IPC under this same guard. The child
  // inherits the guard on the calling thread, and releases its own copy.
  vm::ReclaimGuard reclaim;
  {
    shm::Hold h(g->lock);
    for (int k = 0; k < kMaxProcs; ++k)
      if (!g->procs[k].used) { pslot = k; break; }
    if (pslot < 0) return trap::Sys::fail(d::EAGAIN_);
    pid = g->next_pid++;
    slot = ipc::task_create_for_spawn(pid, self().task, /*inherit_vm=*/true);
    if (slot < 0) return trap::Sys::fail(d::EAGAIN_);
    Proc& p = new_child(pslot);
    p.pid = pid;
    p.ppid = self().pid;
    p.pgid = self().pgid ? self().pgid : kProcessGroup;
    p.sid = self().sid ? self().sid : kProcessGroup;
    p.host_pgid = self().host_pgid;
    p.cred = self().cred;
    p.persona = self().persona;
    p.asid = self().asid ? self().asid : 100000;
    p.coalition_id[0] = self().coalition_id[0] ? self().coalition_id[0] : 1;
    p.coalition_id[1] = self().coalition_id[1] ? self().coalition_id[1] : 2;
    p.start_abstime = commpage::absolute_time();
    const char* cur_cwd = path::cwd();
    snprintf(p.cwd, sizeof p.cwd, "%s", (cur_cwd && cur_cwd[0]) ? cur_cwd : "/");
    p.sandboxed = self().sandboxed;
    memcpy(p.container, self().container, sizeof p.container);
    p.task = slot;
    snprintf(p.path, sizeof p.path, "%s", self().path);
    p.dyld = self().dyld;
    p.image = self().image;  // the same image, and the descriptor on it is inherited
    p.tweak_injected = self().tweak_injected;
    p.tweak_daemon = self().tweak_daemon;
    memcpy(p.comm, self().comm, sizeof p.comm);
  }
  pid_t host = fork_guest();
  if (host < 0) {
    int e = errno;
    discard_child(pslot, slot, pid, 0);
    return trap::Sys::fail(d::err(e));
  }
  if (host > 0) {
    publish_child(pslot, pid, host);
    ILOG(kTrap, "  fork -> pid %d (host %d, task %d)", pid, host, slot);
    return trap::Sys::ok(static_cast<uint64_t>(pid), 0);
  }
  g_self = pslot;
  {
    shm::Hold h(g->lock);
    g->procs[pslot].host_pid = getpid();
  }
  ipc::become_task(slot);
  threads::reset_after_fork();
  g_ending.store(0, std::memory_order_relaxed);  // (another thread of the parent's may have begun to end it)
  kevent::reset_after_fork();
  gpu::reset_after_fork();
  iosurface::reset_after_fork();
  iokit::reset_after_fork();
  trap::reset_sync(/*forked=*/true);
  iosurface::finish_fork_cleanup();
  if (ThreadHost* th = current_thread()) {
    th->host_tid = static_cast<int32_t>(gettid());
    th->thread_port = ipc::kobject_port(mig::Kobj::kThread, 0);
    th->reply_port = 0;
    guest_signals_on_fork(th);
  }
  trap::necp_reset(trap::NecpReset::Fork);
  return trap::Sys::ok(static_cast<uint64_t>(pid), 1);
}

// execve(path, argv, envp)
trap::Sys execve(trap::Ctx& c, const uint64_t* a) {
  char hpath[path::kMax], gpath[path::kMax];
  const char* input = reinterpret_cast<const char*>(a[0]);
  if (snprintf(gpath, sizeof gpath, "%s", input) >= static_cast<int>(sizeof gpath))
    return trap::Sys::fail(d::ENAMETOOLONG_);
  if (int e = path::resolve(gpath, true, hpath)) return trap::Sys::fail(e);
  if (access(hpath, X_OK) != 0) return trap::Sys::fail(d::err(errno));
  char** argv = copy_strings(a[1]);
  char** append;
  char** envp = copy_strings(a[2], &append);
  PreparedScript prepared;
  if (int e = prepare_script(gpath, argv, prepared)) {
    for (char** s = argv; *s; ++s) free(*s);
    for (char** s = envp; *s; ++s) free(*s);
    free(argv);
    free(envp);
    return trap::Sys::fail(e);
  }
  // Other threads of the old image end with it (exec keeps only the calling thread).
  stay_if_ending();
  threads::kill_others();
  threads::reset_after_fork();
  kevent::reset_after_fork(/*forked=*/false);
  gpu::reset_after_fork();
  iosurface::reset_after_fork();
  iokit::reset_after_fork();
  trap::reset_sync(/*forked=*/false);
  note_exec();
  trap::necp_reset(trap::NecpReset::Exec);
  enter_exec(prepared.path, prepared.argv.empty() ? argv : prepared.argv.data(), envp, append, nullptr);
}

// The identity the calling thread has assumed (settid), if any: that of the process whose
// pid is t_assumed_by. A fork's child (another pid) acts as its process again: XNU takes
// the child's credentials from the process, not from the forking thread.
static thread_local int32_t t_assumed_by;  // 0: none
static thread_local Cred t_cred;

static bool assumed() { return t_assumed_by && t_assumed_by == self().pid; }

Cred& cred() { return assumed() ? t_cred : self().cred; }

bool set_ids(bool gid, idroid::cred::Which which, uint32_t a, uint32_t b, Cred* result) {
  // Serialize the decision and commit with other setters and fork's credential snapshot.
  shm::Hold h(g->lock);
  Cred& cr = cred();
  uint32_t& real = gid ? cr.rgid : cr.ruid;
  uint32_t& eff = gid ? cr.egid : cr.euid;
  uint32_t& saved = gid ? cr.svgid : cr.svuid;
  idroid::cred::Ids ids{real, eff, saved};
  if (!idroid::cred::set_ids(ids, which, a, b, cr.euid == 0)) return false;
  if (real != ids.real) real = ids.real;
  if (eff != ids.eff) eff = ids.eff;
  if (saved != ids.saved) saved = ids.saved;
  *result = cr;
  return true;
}

bool assumed_identity() { return assumed(); }

int assume_identity(uint32_t uid, uint32_t gid) {
  shm::Hold h(g->lock);
  if (self().cred.euid != 0) return d::EPERM_;
  if (uid == kAuthIdNone) {
    if (!assumed()) return d::EPERM_;
    t_assumed_by = 0;
    return 0;
  }
  if (assumed()) return d::EPERM_;
  t_cred = {uid, uid, uid, gid, gid, gid};
  t_assumed_by = self().pid;
  return 0;
}

// The Sandbox policy. Profiles are not evaluated here, so nothing is ever denied; what is
// kept is whether a process has had one applied, which programs ask about themselves
// (sandbox_check with no operation) and some insist on.
void set_sandboxed() { self().sandboxed = true; }

bool sandboxed(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  // On the phone, locationd needs LaunchServices' store to resolve the apps in its
  // authorization registry. ikernel models a profile as one bit. Reporting that bit
  // to lsd here makes it refuse the mapping (-54), so even granted clients have no
  // effective registration. Model the store access for this pair only. locationd
  // still sees its own profile and decides each client's location authorization.
  if (p && identity::phone() && !strcmp(self().path, "/usr/libexec/lsd") &&
      !strcmp(p->path, "/usr/libexec/locationd"))
    return false;
  return p && p->sandboxed;
}

bool tweak_injected(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p && p->tweak_injected;
}

void set_container(int32_t pid, const char* path) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid ? pid : self().pid);
  if (!p) return;
  if (path && path[0]) snprintf(p->container, sizeof p->container, "%s", path);
  else p->container[0] = 0;
}

void issue_container(int32_t pid, const char* path) {
  if (pid <= 0 || path[0] != '/' || strlen(path) >= sizeof(Proc::pending_container)) return;
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (p) snprintf(p->pending_container, sizeof p->pending_container, "%s", path);
}

void consume_container(const char* path) {
  shm::Hold h(g->lock);
  Proc& p = self();
  if (!p.pending_container[0] || strcmp(path, p.pending_container)) return;
  snprintf(p.container, sizeof p.container, "%s", p.pending_container);
  p.pending_container[0] = 0;
}

bool container_of_pid(int32_t pid, char* out, size_t cap) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid ? pid : self().pid);
  if (!p || !p->container[0]) return false;
  snprintf(out, cap, "%s", p->container);
  return true;
}

uint32_t persona_of_pid(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return kNoPersona;
  if (p->persona == kNoPersona && identity::watch()) return kSystemPersona;
  return p->persona;
}

int32_t asid() {
  int32_t v = __atomic_load_n(&self().asid, __ATOMIC_RELAXED);
  return v ? v : 100000;
}

void set_asid(int32_t id) {
  shm::Hold h(g->lock);
  __atomic_store_n(&self().asid, id ? id : 100000, __ATOMIC_RELAXED);
}

int32_t asid_of_pid(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return (p && p->asid) ? p->asid : 100000;
}

bool audit_session_in_use(int32_t asid) {
  // Same process -> IPC order as spawn. A port handed to a child must
  // never disappear between the port lookup and publication in the child.
  shm::Hold h(g->lock);
  for (const auto& p : allocated_procs())
    if (p.used && p.asid == asid) return true;
  return ipc::audit_session_has_port(asid);
}

bool cred_of_pid(int32_t pid, Cred* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  *out = p->cred;
  return true;
}

int host_pids(int32_t* out, int cap) {
  shm::Hold h(g->lock);
  int n = 0;
  for (auto& p : allocated_procs())
    if (p.used && !p.exited && p.host_pid > 0 && n < cap) out[n++] = p.host_pid;
  return n;
}

int guest_pids(int32_t (&out)[kMaxProcs]) {
  shm::Hold h(g->lock);
  int n = 0;
  for (auto& p : allocated_procs())
    if (p.used && !p.exited && p.host_pid > 0) out[n++] = p.pid;
  return n;
}

int filter_pids(int type, uint32_t arg, int32_t (&out)[kMaxProcs]) {
  shm::Hold h(g->lock);
  int n = 0;
  for (auto& p : allocated_procs()) {
    if (!p.used || p.exited || p.host_pid <= 0) continue;
    bool ok = false;
    switch (type) {
      case 1: ok = true; break;                                  // PROC_ALL_PIDS
      case 2: ok = static_cast<uint32_t>(p.pgid) == arg; break;  // PROC_PGRP_ONLY
      case 4: ok = p.cred.euid == arg; break;                    // PROC_UID_ONLY
      case 5: ok = p.cred.ruid == arg; break;                    // PROC_RUID_ONLY
      case 6: ok = static_cast<uint32_t>(p.ppid) == arg; break;  // PROC_PPID_ONLY
      default: ok = (p.pid == self().pid); break;
    }
    if (ok) out[n++] = p.pid;
  }
  return n;
}

// Sum non-PROT_NONE mappings inside [vm::kGuestLo, vm::guest_hi()) so virtual memory
// metrics reflect guest allocations rather than ikernel's PROT_NONE reservation.
uint64_t guest_vsize(int host_pid) {
  if (host_pid <= 0) return 0;
  char path[64], line[512];
  snprintf(path, sizeof path, "/proc/%d/maps", host_pid);
  FILE* f = fopen(path, "re");
  if (!f) return 0;
  const uint64_t ghi = vm::guest_hi();
  uint64_t total = 0;
  while (fgets(line, sizeof line, f)) {
    unsigned long long lo = 0, hi = 0;
    char perm[8] = {};
    if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perm) != 3) continue;
    if (perm[0] == '-' && perm[1] == '-' && perm[2] == '-') continue;
    if (hi <= vm::kGuestLo || lo >= ghi) continue;
    uint64_t a = lo < vm::kGuestLo ? vm::kGuestLo : lo;
    uint64_t b = hi > ghi ? ghi : hi;
    if (b > a) total += b - a;
  }
  fclose(f);
  return total;
}

// Host page sizes vary. /proc reports KiB, while Mach and libproc use bytes.
// Charge anonymous memory (including swapped pages) to the task, excluding
// shared file mappings such as the dyld cache from its footprint.
bool memory(int host_pid, Memory& out, bool want_vsize) {
  if (host_pid <= 0) return false;
  char path[64], line[256];
  snprintf(path, sizeof path, "/proc/%d/status", host_pid);
  FILE* f = fopen(path, "re");
  if (!f) return false;
  out = {};
  uint64_t host_vmsize = 0;
  while (fgets(line, sizeof line, f)) {
    char key[40];
    unsigned long long val;
    if (sscanf(line, "%39s %llu", key, &val) != 2) continue;
    if (!strcmp(key, "VmSize:")) host_vmsize = val * 1024;
    else if (!strcmp(key, "VmRSS:")) out.resident = val * 1024;
    else if (!strcmp(key, "VmHWM:")) out.peak = val * 1024;
    else if (!strcmp(key, "RssAnon:")) out.anon = val * 1024;
    else if (!strcmp(key, "RssFile:")) out.file = val * 1024;
    else if (!strcmp(key, "VmLck:")) out.locked = val * 1024;
    else if (!strcmp(key, "VmSwap:")) out.swap = val * 1024;
    else if (!strcmp(key, "voluntary_ctxt_switches:") || !strcmp(key, "nonvoluntary_ctxt_switches:"))
      out.csw += val;
  }
  fclose(f);
  if (!host_vmsize && !out.resident) return false;
  if (want_vsize) {
    uint64_t gv = guest_vsize(host_pid);
    out.size = gv ? gv : out.resident;
  }
  return true;
}

void set_cwd(const char* guest_cwd) {
  if (!g || !guest_cwd || !guest_cwd[0]) return;
  shm::Hold h(g->lock);
  snprintf(self().cwd, sizeof self().cwd, "%s", guest_cwd);
}

bool cwd_of(int32_t pid, char* out, size_t cap) {
  if (!g || !out || !cap) return false;
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p || p->exited) return false;
  snprintf(out, cap, "%s", p->cwd[0] ? p->cwd : "/");
  return true;
}

DiskIO disk_io(int host_pid) {
  DiskIO io{};
  if (host_pid <= 0) return io;
  char path[64], line[128];
  snprintf(path, sizeof path, "/proc/%d/io", host_pid);
  FILE* f = fopen(path, "re");
  if (!f) return io;
  while (fgets(line, sizeof line, f)) {
    unsigned long long bytes;
    if (sscanf(line, "read_bytes: %llu", &bytes) == 1) io.read = bytes;
    if (sscanf(line, "write_bytes: %llu", &bytes) == 1) io.written = bytes;
  }
  fclose(f);
  return io;
}

int32_t host_pid_of(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return (p && !p->exited) ? p->host_pid : -1;
}

bool coalition_of_pid(int32_t pid, uint64_t (&ids)[2]) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p || p->exited) return false;
  ids[0] = p->coalition_id[0] ? p->coalition_id[0] : 1;
  ids[1] = p->coalition_id[1] ? p->coalition_id[1] : 2;
  return true;
}

int list_coalitions(int type, bool own_only, uint32_t euid, CoalitionEntry* out, int max_out) {
  shm::Hold h(g->lock);
  CoalitionEntry found[kMaxProcs * 2];
  int n = 0;
  auto add = [&](uint64_t id, uint32_t t) {
    if (!id) return;
    for (int i = 0; i < n; ++i) {
      if (found[i].id == id && found[i].type == t) {
        found[i].tasks++;
        return;
      }
    }
    if (n < kMaxProcs * 2) found[n++] = {id, t, 1};
  };
  for (const auto& p : allocated_procs()) {
    if (!p.used || p.exited || p.host_pid <= 0) continue;
    if (own_only && p.cred.euid != euid && p.pid != self().pid) continue;
    if (type < 0 || type == 0) add(p.coalition_id[0] ? p.coalition_id[0] : 1, 0);
    if (type < 0 || type == 1) add(p.coalition_id[1] ? p.coalition_id[1] : 2, 1);
  }
  if (out && max_out > 0) {
    int copy = n < max_out ? n : max_out;
    memcpy(out, found, copy * sizeof(CoalitionEntry));
  }
  return n;
}

int coalition_pids(uint64_t cid, bool own_only, uint32_t euid, int32_t* out, int max_out, bool* exists_any) {
  shm::Hold h(g->lock);
  int n = 0;
  bool any = false;
  for (const auto& p : allocated_procs()) {
    if (!p.used || p.exited || p.host_pid <= 0) continue;
    uint64_t r = p.coalition_id[0] ? p.coalition_id[0] : 1;
    uint64_t j = p.coalition_id[1] ? p.coalition_id[1] : 2;
    if (r == cid || j == cid) {
      any = true;
      if (own_only && p.cred.euid != euid && p.pid != self().pid) continue;
      if (out && n < max_out) out[n] = p.pid;
      ++n;
    }
  }
  if (exists_any) *exists_any = any;
  return n;
}

void record_net(bool tcp, bool send, bool loopback, uint64_t bytes, uint64_t packets) {
  if (!g) return;
  auto& t = g->transfers;
  if (loopback) {
    (send ? t.lo_sent : t.lo_received).fetch_add(bytes, std::memory_order_relaxed);
    (send ? t.lo_packets_out : t.lo_packets_in).fetch_add(packets, std::memory_order_relaxed);
  } else {
    (send ? t.sent : t.received).fetch_add(bytes, std::memory_order_relaxed);
    (send ? t.packets_out : t.packets_in).fetch_add(packets, std::memory_order_relaxed);
  }
  Proc& p = self();
  if (tcp) {
    __atomic_fetch_add(send ? &p.tcp_tx_bytes : &p.tcp_rx_bytes, bytes, __ATOMIC_RELAXED);
    __atomic_fetch_add(send ? &p.tcp_tx_packets : &p.tcp_rx_packets, packets, __ATOMIC_RELAXED);
  } else {
    __atomic_fetch_add(send ? &p.udp_tx_bytes : &p.udp_rx_bytes, bytes, __ATOMIC_RELAXED);
    __atomic_fetch_add(send ? &p.udp_tx_packets : &p.udp_rx_packets, packets, __ATOMIC_RELAXED);
  }
}

int snapshot_net(NetSnapshot* out, int max_out) {
  if (!g || max_out <= 0) return 0;
  shm::Hold h(g->lock);
  int n = 0;
  for (const auto& p : allocated_procs()) {
    if (!p.used || p.exited || p.host_pid <= 0) continue;
    uint64_t trxb = __atomic_load_n(&p.tcp_rx_bytes, __ATOMIC_RELAXED);
    uint64_t ttxb = __atomic_load_n(&p.tcp_tx_bytes, __ATOMIC_RELAXED);
    uint64_t urxb = __atomic_load_n(&p.udp_rx_bytes, __ATOMIC_RELAXED);
    uint64_t utxb = __atomic_load_n(&p.udp_tx_bytes, __ATOMIC_RELAXED);
    if (!(trxb | ttxb | urxb | utxb)) continue;
    if (n >= max_out) break;
    auto& s = out[n++];
    s.pid = p.pid;
    s.uid = p.cred.euid;
    memcpy(s.comm, p.comm, sizeof s.comm);
    s.tcp_rx_bytes = trxb;
    s.tcp_tx_bytes = ttxb;
    s.tcp_rx_packets = __atomic_load_n(&p.tcp_rx_packets, __ATOMIC_RELAXED);
    s.tcp_tx_packets = __atomic_load_n(&p.tcp_tx_packets, __ATOMIC_RELAXED);
    s.udp_rx_bytes = urxb;
    s.udp_tx_bytes = utxb;
    s.udp_rx_packets = __atomic_load_n(&p.udp_rx_packets, __ATOMIC_RELAXED);
    s.udp_tx_packets = __atomic_load_n(&p.udp_tx_packets, __ATOMIC_RELAXED);
  }
  return n;
}

uint64_t start_abstime_of(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return (p && !p->exited) ? p->start_abstime : 0;
}

trap::Sys setsid() {
  pid_t r = ::setsid();
  if (r < 0) {
    // Allow best-effort fallback only when the first guest process (pid 1) inherited host
    // process-group leadership from its launcher; real forked children get POSIX EPERM if
    // already a process group leader.
    shm::Hold h(g->lock);
    if (self().pid != 1 && self().pgid == self().pid) return trap::Sys::fail(d::EPERM_);
    self().sid = self().pid;
    self().pgid = self().pid;
    self().host_pgid = static_cast<int32_t>(::getpgrp());
    return trap::Sys::ok(static_cast<uint64_t>(self().pid));
  }
  shm::Hold h(g->lock);
  self().sid = self().pid;
  self().pgid = self().pid;
  self().host_pgid = static_cast<int32_t>(r);
  return trap::Sys::ok(static_cast<uint64_t>(self().pid));
}

trap::Sys getsid(int32_t gpid) {
  if (gpid < 0) return trap::Sys::fail(d::EINVAL_);
  shm::Hold h(g->lock);
  Proc* p = by_pid(gpid ? gpid : self().pid);
  if (!p || p->exited) return trap::Sys::fail(d::ESRCH_);
  return trap::Sys::ok(static_cast<uint64_t>(p->sid ? p->sid : kProcessGroup));
}

trap::Sys setpgid(int32_t gpid, int32_t gpgid) {
  if (gpid < 0 || gpgid < 0) return trap::Sys::fail(d::EINVAL_);
  int32_t target_gpid = gpid ? gpid : self().pid;
  int32_t target_gpgid = gpgid ? gpgid : target_gpid;
  pid_t target_hpid = -1;
  pid_t target_hpgid = -1;
  {
    shm::Hold h(g->lock);
    Proc* target = by_pid(target_gpid);
    if (!target || target->exited) return trap::Sys::fail(d::ESRCH_);
    // The first guest process can lead a session without leading its host's.
    if (target->sid == target->pid) return trap::Sys::fail(d::EPERM_);
    target_hpid = target->host_pid;
    if (target_gpgid == target_gpid) {
      target_hpgid = target->host_pid;
    } else {
      for (const auto& p : allocated_procs()) {
        if (p.used && !p.exited && p.pgid == target_gpgid && p.sid == target->sid && p.host_pgid > 0) {
          target_hpgid = p.host_pgid;
          break;
        }
      }
      if (target_hpgid <= 0) {
        Proc* leader = by_pid(target_gpgid);
        if (leader && !leader->exited && leader->sid == target->sid && leader->host_pid > 0)
          target_hpgid = leader->host_pid;
      }
      if (target_hpgid <= 0) return trap::Sys::fail(d::EPERM_);
    }
  }
  if (::setpgid(target_hpid, target_hpgid) != 0) return trap::Sys::fail(d::err(errno));
  shm::Hold h(g->lock);
  if (Proc* target = by_pid(target_gpid)) {
    target->pgid = target_gpgid;
    target->host_pgid = static_cast<int32_t>(target_hpgid);
  }
  return trap::Sys::ok();
}

trap::Sys getpgid(int32_t gpid) {
  if (gpid < 0) return trap::Sys::fail(d::EINVAL_);
  shm::Hold h(g->lock);
  Proc* p = by_pid(gpid ? gpid : self().pid);
  if (!p || p->exited) return trap::Sys::fail(d::ESRCH_);
  return trap::Sys::ok(static_cast<uint64_t>(p->pgid ? p->pgid : kProcessGroup));
}

int32_t pgid_of(int32_t gpid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(gpid ? gpid : self().pid);
  return (p && p->pgid) ? p->pgid : kProcessGroup;
}

int32_t host_pgid_of_guest(int32_t guest_pgid) {
  if (guest_pgid <= 0) return -1;
  shm::Hold h(g->lock);
  for (const auto& p : allocated_procs())
    if (p.used && !p.exited && p.pgid == guest_pgid && p.host_pgid > 0) return p.host_pgid;
  Proc* leader = by_pid(guest_pgid);
  if (leader && !leader->exited && leader->host_pid > 0) return leader->host_pid;
  return -1;
}

int32_t guest_pgid_of_host(int32_t host_pgid) {
  if (host_pgid <= 0) return kProcessGroup;
  shm::Hold h(g->lock);
  for (const auto& p : allocated_procs())
    if (p.used && !p.exited && p.host_pgid == host_pgid && p.pgid > 0) return p.pgid;
  for (const auto& p : allocated_procs())
    if (p.used && p.host_pgid == host_pgid && p.pgid > 0) return p.pgid;
  if (Proc* leader = by_host_pid(host_pgid)) return leader->pgid ? leader->pgid : leader->pid;
  return kProcessGroup;
}

int32_t guest_pid_of(int32_t host_pid) {
  shm::Hold h(g->lock);
  Proc* p = by_host_pid(host_pid);
  return p ? p->pid : -1;
}

int32_t guest_pid_of_signal_safe(int32_t host_pid) {
  if (!g || host_pid <= 0) return -1;
  const int end = g->proc_hi.load(std::memory_order_acquire);
  for (int i = 0; i < end; ++i) {
    if (!__atomic_load_n(&g->procs[i].used, __ATOMIC_ACQUIRE)) continue;
    if (__atomic_load_n(&g->procs[i].host_pid, __ATOMIC_RELAXED) == host_pid) {
      int32_t pid = __atomic_load_n(&g->procs[i].pid, __ATOMIC_RELAXED);
      if (__atomic_load_n(&g->procs[i].used, __ATOMIC_ACQUIRE) &&
          __atomic_load_n(&g->procs[i].host_pid, __ATOMIC_RELAXED) == host_pid)
        return pid;
    }
  }
  return -1;
}

bool take_child_exited() {
  return g && __atomic_exchange_n(&self().child_exited, 0, __ATOMIC_ACQ_REL) != 0;
}

void reap_auto_reaped_children() {
  int st = 0;
  for (;;) {
    pid_t r = waitpid(-1, &st, WNOHANG);
    if (r <= 0) break;
    int32_t out_pid = 0;
    int reap_task = -1;
    {
      shm::Hold h(g->lock);
      Proc* p = by_host_pid(r);
      if (p) {
        out_pid = p->pid;
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
          p->exited = true;
          p->used = false;
          reap_task = take_task(*p);
        }
      }
    }
    if (reap_task >= 0) ipc::task_destroy(reap_task, out_pid);
    if (WIFEXITED(st) || WIFSIGNALED(st)) torch::release_process(static_cast<int32_t>(r));
  }
}

// wait4(pid, status*, options, rusage*)
trap::Sys wait4(trap::Ctx& c, const uint64_t* a) {
  const bool autoreap = guest_sigchld_autoreap();
  if (autoreap) reap_auto_reaped_children();
  int32_t gpid = static_cast<int32_t>(a[0]);
  pid_t hpid = -1;
  if (gpid > 0) {
    shm::Hold h(g->lock);
    Proc* p = by_pid(gpid);
    if (!p || p->ppid != self().pid) return trap::Sys::fail(d::ECHILD_);
    hpid = p->host_pid;
  }
  int options = static_cast<int>(a[2]) & (WNOHANG | WUNTRACED);
  for (;;) {
    int st = 0;
    pid_t r;
    do {
      r = waitpid(hpid, &st, options);
      if (r < 0 && errno == EINTR && guest_signal_has_pending(c.th))
        return trap::Sys::fail(d::EINTR_);
    } while (r < 0 && errno == EINTR);
    if (r < 0) return trap::Sys::fail(d::err(errno));
    if (r == 0) return trap::Sys::ok(0);
    int32_t out_pid = 0;
    int reap_task = -1;
    {
      shm::Hold h(g->lock);
      Proc* p = by_host_pid(r);
      if (p) {
        out_pid = p->pid;
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
          p->exited = true;
          p->used = false;
          reap_task = take_task(*p);
        }
      }
    }
    if (reap_task >= 0) ipc::task_destroy(reap_task, out_pid);  // when the child could not (killed)
    if (WIFEXITED(st) || WIFSIGNALED(st)) torch::release_process(static_cast<int32_t>(r));
    if (autoreap && (WIFEXITED(st) || WIFSIGNALED(st))) continue;
    int dst = wait_status_to_darwin(st);
    if (a[1]) memcpy(reinterpret_cast<void*>(a[1]), &dst, 4);
    if (a[3]) memset(reinterpret_cast<void*>(a[3]), 0, 144);
    return trap::Sys::ok(static_cast<uint64_t>(out_pid));
  }
}

// kill(pid, signum, posix)
trap::Sys kill(trap::Ctx& c, const uint64_t* a) {
  int32_t gpid = static_cast<int32_t>(a[0]);
  int sig = darwin_signal_to_linux(static_cast<int>(a[1]));
  if (gpid == -1) {
    ILOG(kMissing, "kill to all processes (-1)");
    return trap::Sys::ok();
  }
  if (gpid <= 0) {
    // Signal a guest process group: gpid == 0 targets self's group; gpid < -1 targets -gpid.
    // Deliver individually to live guest host_pids in the group so host processes are never hit.
    int32_t target_gpgid = (gpid == 0) ? self().pgid : -gpid;
    pid_t targets[kMaxProcs];
    int ntargets = 0;
    {
      shm::Hold h(g->lock);
      for (auto& p : allocated_procs()) {
        if (!p.used || p.exited || p.pgid != target_gpgid || p.host_pid <= 0) continue;
        if (sig == SIGCONT && p.suspend_count > 0) {
          __atomic_store_n(&p.suspend_count, 0, __ATOMIC_RELEASE);
          shm::wake_all(&p.suspend_seq);
        }
        if (p.pid == self().pid && sig != 0 && sig != SIGKILL && sig != SIGSTOP && sig != SIGCONT &&
            !guest_signal_is_caught(static_cast<int>(a[1])))
          continue;
        targets[ntargets++] = p.host_pid;
      }
    }
    if (ntargets == 0) return trap::Sys::fail(d::ESRCH_);
    if (sig == 0) return trap::Sys::ok();
    int sent = 0;
    int last_err = 0;
    for (int i = 0; i < ntargets; ++i) {
      if (::kill(targets[i], sig) == 0) ++sent;
      else last_err = errno;
    }
    if (sent == 0 && last_err) return trap::Sys::fail(d::err(last_err));
    return trap::Sys::ok();
  }
  pid_t hpid;
  {
    shm::Hold h(g->lock);
    Proc* p = by_pid(gpid);
    if (!p) return trap::Sys::fail(d::ESRCH_);
    if (sig == 0) return trap::Sys::ok();
    // A fork/spawn reservation has a guest PID before it has a host PID.
    // Passing zero to Linux kill would signal the caller's entire process group.
    hpid = p->host_pid;
    if (hpid <= 0) return trap::Sys::fail(d::ESRCH_);
    if (sig == SIGCONT && p->suspend_count > 0) {
      // Also releases a child held by POSIX_SPAWN_START_SUSPENDED.
      __atomic_store_n(&p->suspend_count, 0, __ATOMIC_RELEASE);
      shm::wake_all(&p->suspend_seq);
    }
  }
  if (gpid == self().pid && sig != SIGKILL && sig != SIGSTOP && sig != SIGCONT &&
      !guest_signal_is_caught(static_cast<int>(a[1]))) {
    ILOG(kMissing, "kill(self, %d): guest signal has no handler", static_cast<int>(a[1]));
    return trap::Sys::ok();
  }
  if (::kill(hpid, sig) != 0) return trap::Sys::fail(d::err(errno));
  if (sig == SIGKILL) {
    // Its parent looks for dead children when the process events change: tell it once
    // the process is gone (a moment; not waited for longer).
    for (int i = 0; i < 50; ++i) {
      char path[40], buf[128];
      snprintf(path, sizeof path, "/proc/%d/stat", hpid);
      int fd = open(path, O_RDONLY | O_CLOEXEC);
      if (fd < 0) break;
      ssize_t n = read(fd, buf, sizeof buf - 1);
      close(fd);
      if (n <= 0) break;
      buf[n] = 0;
      const char* paren = strrchr(buf, ')');
      if (paren && (paren[2] == 'Z' || paren[2] == 'X')) break;
      usleep(2000);
    }
    shm::wake_all(&g->events);
  }
  return trap::Sys::ok();
}

bool path_of(int32_t pid, char* out, size_t cap) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  if (out && cap) snprintf(out, cap, "%s", p->path);
  return true;
}

bool image_of(int32_t pid, char* path, size_t cap, ExecImage* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  if (path && cap) snprintf(path, cap, "%s", p->path);
  *out = p->image;
  out->host_pid = p->host_pid;  // a fork's child holds the descriptor its parent did
  return true;
}

bool is_image_fd(int fd) { return fd >= 0 && (fd == g_image_fd || fd == panel::bili_fd); }

bool update_dyld_info(uint64_t addr, uint64_t size) {
  shm::Hold h(g->lock);
  DyldInfo& info = self().dyld;
  // XNU task.c allows one nonzero-to-nonzero transition (dyld moving into the cache).
  if (info.finalized) return false;
  info = {addr, size, info.addr != 0 && addr != 0};
  return true;
}

bool dyld_info_of_pid(int32_t pid, uint64_t* addr, uint64_t* size) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p || p->exited || p->task_gone) return false;
  *addr = p->dyld.addr;
  *size = p->dyld.size;
  return true;
}

int32_t ppid_of(int32_t pid) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  return p ? p->ppid : -1;
}

bool info_of_pid(int32_t pid, Info* out) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return false;
  memcpy(out->comm, p->comm, sizeof out->comm);
  out->ppid = p->ppid;
  out->cred = p->cred;
  out->exited = p->exited;
  return true;
}

trap::Sys getppid() { return trap::Sys::ok(static_cast<uint64_t>(self().ppid)); }

trap::Sys suspend_resume(int32_t pid, bool suspend) {
  shm::Hold h(g->lock);
  Proc* p = by_pid(pid);
  if (!p) return trap::Sys::fail(d::ESRCH_);
  if (suspend) {
    __atomic_add_fetch(&p->suspend_count, 1, __ATOMIC_RELEASE);
  } else if (p->suspend_count > 0) {
    __atomic_sub_fetch(&p->suspend_count, 1, __ATOMIC_RELEASE);
    shm::wake_all(&p->suspend_seq);
  }
  return trap::Sys::ok();
}

int task_suspend_resume(int task, bool suspend) {
  int32_t pid = -1;
  {
    shm::Hold h(g->lock);
    for (auto& p : allocated_procs())
      if (p.used && !p.exited && p.task == task) pid = p.pid;
    if (pid < 0) return 4;
  }
  trap::Sys r = suspend_resume(pid, suspend);
  return r.err ? 4 : 0;
}

}  // namespace idroid::proc
