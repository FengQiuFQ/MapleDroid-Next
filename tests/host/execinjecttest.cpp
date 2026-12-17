// SPDX-License-Identifier: GPL-3.0-or-later

// Execute the actual proc exec/fork/image and csops paths. Only guest mapping,
// guest entry and unrelated subsystem reset hooks are replaced. The optional
// library selector and its filesystem checks are the production fairplay.cpp.
#include <csetjmp>
#include <filesystem>
#include <string>
#include <vector>

#include "../../kernel/proc.cpp"
#include "../../kernel/codesign.cpp"

static bool relaxed(int32_t pid = 0);
static void exec(bool inherited = false);

namespace {
std::jmp_buf* entered;
std::string inserted;
std::string shim;
int mutate_at_stack;
int replace_at_stack;
int failures;
int drained_readers;
void (*exec_observer)();
std::string mapped_path;
uint64_t mapped_inode;
std::vector<std::string> stack_args;
idroid::ThreadHost host_thread{};

void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

void set_shim(bool present) {
  if (!present) {
    unlink(shim.c_str());
    return;
  }
  int fd = open(shim.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0 || write(fd, "synthetic sentinel, never mapped", 32) != 32) abort();
  close(fd);
}
}  // namespace

namespace idroid {
char g_exe_path[path::kMax];
uint32_t g_log_mask;
char g_log_only[256];
void log_program(const char*) {}
void logf(const char*, ...) {}
[[noreturn]] void fatal(const char*, ...) { abort(); }
ThreadHost* current_thread() { return &host_thread; }
ThreadHost* thread_prepare() { return &host_thread; }
// No suspender threads run in this fixture. Keep the real inline call
// publication exchange, replacing only the wait for those absent readers.
void drain_call_reader() {
  check(host_thread.call_state == 0, "exec closes publication before draining readers");
  ++drained_readers;
}
void guest_signals_on_exec(ThreadHost*) {}
void guest_signals_on_fork(ThreadHost*) {}
bool guest_sigchld_autoreap() { return false; }
void probes_enable(bool) {}
void probes_before_fork() {}
void probes_after_fork() {}
extern "C" [[noreturn]] void idroid_enter_guest_regs(const uint64_t*) {
  std::longjmp(*entered, 1);
}
}  // namespace idroid

namespace idroid::loader {
uint32_t g_platform = 2;
const char* shared_cache_dir() { return "/synthetic/cache"; }
void reset_and_map_shared_cache(const char*) {}
int map_executable(int fd, const char*, const char* path, Image*, bool) {
  struct stat st{};
  if (fstat(fd, &st)) abort();
  mapped_inode = st.st_ino;
  mapped_path = path;
  close(fd);
  return 0;
}
int map_dylinker(const char*, Image* out) { out->entry = 1; return 0; }
uint64_t build_stack(const Image&, const char*, int argc, const char* const* argv, const char* const* envp,
                     uint64_t* lo, uint64_t* hi, uint32_t) {
  stack_args.clear();
  for (int i = 0; i < argc; ++i) stack_args.emplace_back(argv[i]);
  inserted.clear();
  for (auto p = envp; p && *p; ++p)
    if (!strncmp(*p, "DYLD_INSERT_LIBRARIES=", 22)) inserted = *p + 22;
  // This change is after selection but before the image is entered. Re-probing
  // here or during STATUS would disagree with the environment being published.
  if (mutate_at_stack) set_shim(mutate_at_stack > 0);
  // Force another real image transition to finish while the older
  // transition is still preparing its stack, then resume the older one.
  if (replace_at_stack) {
    const bool present = replace_at_stack > 0;
    replace_at_stack = 0;
    set_shim(present);
    ::exec();
  }
  *lo = 0; *hi = 0;
  return 0;
}
}  // namespace idroid::loader

namespace idroid::ipc {
void set_reclaim_buffer(uint64_t, uint64_t) {
  if (exec_observer) exec_observer();
  else check(::relaxed() == (access(shim.c_str(), F_OK) == 0),
             "image and selection are published together");
}
uint32_t kobject_port(mig::Kobj, uint64_t) { return 0; }
mig::Kobj kobject_of(uint32_t, uint64_t*) { return mig::Kobj::kNone; }
void kobject_destroy(uint32_t) {}
int port_deallocate(uint32_t) { return 0; }
int task_create_for_spawn(int32_t, int, bool) { return 1; }
void become_task(int) {}
void task_destroy(int, int32_t) {}
}  // namespace idroid::ipc

namespace idroid::bsd_aio { void reset() {} }
namespace idroid::commpage {
void install() {}
uint64_t absolute_time() { return 1; }
}
namespace idroid::identity { bool phone() { return true; } }
namespace idroid::gpu {
void reset() {}
void before_fork() {}
void after_fork(bool) {}
void reset_after_fork() {}
}
namespace idroid::iosurface {
void reset() {}
void before_fork() {}
void after_fork(bool) {}
void reset_after_fork() {}
void finish_fork_cleanup() {}
}
namespace idroid::iokit { void reset_after_fork() {} }
namespace idroid::torch {
void before_fork() {}
void after_fork(bool) {}
void on_process_exit() {}
}
namespace idroid::battery { void before_fork() {} void after_fork(bool) {} }
namespace idroid::wifi { void before_fork() {} void after_fork(bool) {} }
namespace idroid::fileport { void before_fork() {} void after_fork(bool) {} }
namespace idroid::hostlink {
void battery_before_fork() {} void battery_after_fork(bool) {}
void volume_before_fork() {} void volume_after_fork(bool) {}
void torch_before_fork() {} void torch_after_fork(bool) {}
void wifi_before_fork() {} void wifi_after_fork(bool) {}
}
namespace idroid::kevent {
FdChange::FdChange(int f, int t, Drain d) : from_(f), to_(t), drain_(d) {}
FdChange::~FdChange() = default;
void reset_after_fork(bool) {}
void watch_processes() {}
}
namespace idroid::vm {
ReclaimGuard::ReclaimGuard() = default;
ReclaimGuard::~ReclaimGuard() = default;
void before_fork() {} void after_fork() {}
}
namespace idroid::threads { void reset_after_fork() {} void kill_others() {} }
namespace idroid::trap {
void reset_sync(bool) {}
void necp_before_fork() {} void necp_after_fork() {}
void necp_reset(NecpReset) {}
}

namespace p = idroid::proc;
constexpr const char* app = "/Applications/AppStore.app/AppStore";

static bool relaxed(int32_t pid) {
  idroid::trap::Ctx ctx{};
  uint32_t flags = 0;
  uint64_t args[] = {static_cast<uint64_t>(pid), 0, reinterpret_cast<uint64_t>(&flags), sizeof flags};
  auto r = idroid::trap::csops(ctx, args);
  return !r.err && (flags & 4) && !(flags & (0x800 | 0x2000));
}

static void exec(bool inherited) {
  const char* argv[] = {app, nullptr};
  const char* envp[] = {inherited ? "DYLD_INSERT_LIBRARIES=/explicit.dylib" : "TEST=1", nullptr};
  std::jmp_buf here;
  auto previous = entered;
  entered = &here;
  host_thread.call_state = 2;  // an old call frame claimed by a suspender
  if (!setjmp(here)) p::exec_image(app, argv, envp);
  check(host_thread.call_state == 0, "exec retires the old call publication");
  entered = previous;
}

static void fork_check(bool expected) {
  const auto r = p::fork();
  check(!r.err, "real proc fork succeeds");
  if (r.err) return;
  if (r.v1) _exit(relaxed() == expected ? 0 : 41);
  const int32_t host = p::host_pid_of(static_cast<int32_t>(r.v0));
  int status = 0;
  check(waitpid(host, &status, 0) == host && WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "fork inherits the selected image status");
  check(relaxed(static_cast<int32_t>(r.v0)) == expected, "other process reads the fork image snapshot");
}

int main() {
  char root[] = "/tmp/execinjecttest.XXXXXX";
  if (!mkdtemp(root)) return 2;
  std::filesystem::create_directories(std::string(root) + "/Applications/AppStore.app");
  std::filesystem::create_directories(std::string(root) + "/usr/libexec");
  shim = std::string(root) + "/usr/libexec/libhakios-mescal.dylib";
  int fd = open((std::string(root) + app).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0755);
  if (fd < 0) return 2;
  close(fd);
  idroid::path::set_root(root);
  idroid::shm::init();
  p::init_first(100);
  unsetenv("IDROID_ALLOW_DYLD_INSERT");

  exec();
  check(inserted.empty() && !relaxed(), "absent optional shim leaves the mapped image strict");
  set_shim(true);
  for (int i = 0; i < 3; ++i) check(!relaxed(), "install after exec does not change STATUS");
  fork_check(false);
  exec(true);
  check(inserted == "/usr/libexec/libhakios-mescal.dylib:/explicit.dylib" && relaxed(),
        "fresh exec publishes its one selected environment");
  set_shim(false);
  for (int i = 0; i < 3; ++i) check(relaxed(), "remove after exec does not change STATUS");
  fork_check(true);
  exec();
  check(inserted.empty() && !relaxed(), "same-path reexec clears the previous decision");

  mutate_at_stack = 1;
  exec();
  check(inserted.empty() && !relaxed(), "install between selection and entry does not trigger a second selection");
  mutate_at_stack = -1;
  exec();
  check(!inserted.empty() && relaxed(), "remove between selection and entry preserves the selected environment");
  mutate_at_stack = 0;

  set_shim(true);
  replace_at_stack = -1;
  exec();
  check(!relaxed(), "late selected exec does not overwrite the replacement image");
  replace_at_stack = 1;
  exec();
  check(relaxed(), "late unselected exec does not overwrite the replacement image");

  char host[idroid::path::kMax];
  check(p::record_exec_image("/missing", host) < 0 && !relaxed(), "failed new image does not reuse injection metadata");
  setenv("IDROID_ALLOW_DYLD_INSERT", "1", 1);
  check(relaxed(), "explicit global override remains separate");
  unsetenv("IDROID_ALLOW_DYLD_INSERT");
  check(!relaxed(), "removing explicit override reveals the image decision");
  std::filesystem::remove_all(root);
  printf("exec fixture drained readers: %d\n", drained_readers);
  printf("exec injection snapshot: %s\n", failures ? "FAILED" : "passed");
  return failures != 0;
}
