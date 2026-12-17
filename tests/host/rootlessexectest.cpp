// SPDX-License-Identifier: GPL-3.0-or-later
// Reuse the actual proc exec/fork/STATUS fixture. No library in this test is
// loaded: only entry/mapping are replaced, while path, image and env are real.
#define main snapshot_fixture_main
#include "execinjecttest.cpp"
#undef main

namespace {
unsigned char* mutable_spawn_action;
void mutate_spawn_action() {
  if (mutable_spawn_action) strcpy(reinterpret_cast<char*>(mutable_spawn_action + 16), "elsewhere");
}
}

// No unrelated descriptors, network clients or signal handlers in this fixture.
namespace idroid {
void guest_signals_reset_default(uint32_t) {}
void guest_signals_set_mask(ThreadHost*, uint32_t) {}
}
namespace idroid::identity { bool mac() { return false; } }
namespace idroid::fileport { bool is_endpoint(int) { return false; } }
namespace idroid::ipc {
int special_port_set(int, int, uint32_t) { mutate_spawn_action(); return 0; }
int registered_set(int, int, uint32_t) { return 0; }
}
namespace idroid::kevent {
void FdChange::retired() {}
void fd_gone(int) {}
void fd_duplicated(int, int) {}
}
namespace idroid::vm {
void reset_reclaim_lock_after_fork() {}
}
namespace idroid::trap {
[[noreturn]] void guest_crashed(int) { abort(); }
void net_fd_closed(int) {}
void necp_duplicated(int, int, bool, bool) {}
void SpawnNetFds::snapshot() { memset(this,0,sizeof *this); }
}

namespace {
bool want_managed;
int entry_observations;
constexpr const char* injector = "/var/jb/usr/lib/TweakInject.dylib";

void observe_entry() {
  idroid::proc::ExecImage image{};
  char path[idroid::path::kMax];
  check(p::image_of(p::self_pid(), path, sizeof path, &image), "published image exists");
  check(image.managed_tweak_inject == want_managed && relaxed() == want_managed,
        "managed injection and STATUS are published before reset");
  ++entry_observations;
}

void put_file(const std::string& path, const char* bytes = "synthetic, not executed") {
  std::filesystem::create_directories(std::filesystem::path(path).parent_path());
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
  if (fd < 0 || write(fd, bytes, strlen(bytes)) != static_cast<ssize_t>(strlen(bytes))) abort();
  close(fd);
}

void execute(const char* target, std::initializer_list<const char*> entries = {"TEST=1"}) {
  const char* args[] = {target, "tail", nullptr};
  std::vector<const char*> environment(entries);
  environment.push_back(nullptr);
  std::jmp_buf here;
  auto old = entered;
  entered = &here;
  host_thread.call_state = 2;
  if (!setjmp(here)) p::exec_image(target, args, environment.data());
  check(host_thread.call_state == 0, "managed exec retires old call publication");
  entered = old;
}

void crash_child() {
  const auto r = p::fork();
  check(!r.err, "SpringBoard crash fixture forks");
  if (r.err) return;
  if (r.v1) { p::on_exit(11); _exit(0); }
  int status = 0;
  const int32_t host = p::host_pid_of(static_cast<int32_t>(r.v0));
  check(waitpid(host, &status, 0) == host && WIFEXITED(status), "actual child exit completes");
}

void inherited_fork() {
  const auto r = p::fork();
  check(!r.err, "managed real fork succeeds");
  if (r.err) return;
  if (r.v1) _exit(p::tweak_injected(p::self_pid()) && p::self().tweak_daemon == 1 && relaxed() ? 0 : 41);
  const int32_t child = static_cast<int32_t>(r.v0);
  int status = 0;
  const int32_t host = p::host_pid_of(child);
  check(waitpid(host, &status, 0) == host && WIFEXITED(status) && !WEXITSTATUS(status),
        "real fork retains managed injector and daemon crash identity");
  check(p::tweak_injected(child) && relaxed(child), "observer sees inherited managed image snapshot");
}
}  // namespace

int main() {
  char tmp[] = "/tmp/rootlessexectest.XXXXXX";
  if (!mkdtemp(tmp)) return 2;
  const std::string root(tmp);
  std::filesystem::create_directories(root + "/private/var/jb");
  std::filesystem::create_symlink("private/var", root + "/var");
  const char* springboard = "/System/Library/CoreServices/SpringBoard.app/SpringBoard";
  const char* daemon = "/usr/libexec/exampled";
  for (const char* path : {app, springboard, daemon, "/sbin/launchd", "/usr/libexec/idroid-helper", "/var/jb/bin/sh"})
    put_file(root + path);
  put_file(root + injector);
  put_file(root + "/var/jb/usr/lib/TweakInject/Synthetic.dylib");
  put_file(root + "/System/Library/Caches/idroid/tweak-daemons", "exampled\nlaunchd\nidroid-helper\n");
  shim = root + "/usr/libexec/libhakios-mescal.dylib"; // absent throughout
  idroid::path::set_root(tmp);
  idroid::shm::init();
  p::init_first(100);
  unsetenv("IDROID_ALLOW_DYLD_INSERT");
  exec_observer = observe_entry;

  p::g_sileo_enabled = p::g_tweaks_enabled = false;
  execute(app);
  check(inserted.empty() && !p::tweak_injected(100), "default boot leaves rootless injection off");
  p::g_sileo_enabled = true;
  execute(app);
  check(inserted.empty(), "Sileo alone does not load plugins");
  p::g_sileo_enabled = false; p::g_tweaks_enabled = true;
  execute(app);
  check(inserted.empty(), "plugins alone do not load without Sileo opt-in");

  p::g_sileo_enabled = true;
  want_managed = true;
  execute(app, {"DYLD_INSERT_LIBRARIES=/explicit.dylib"});
  check(inserted == std::string(injector) + ":/explicit.dylib" && p::tweak_injected(100),
        "both opt-ins merge injector and preserve explicit library");
  execute(app, {"DYLD_INSERT_LIBRARIES=/var/jb/usr/lib/TweakInject.dylib:/explicit.dylib"});
  check(inserted == std::string(injector) + ":/explicit.dylib", "existing injector is not duplicated");
  check(idroid::path::chdir("/Applications/AppStore.app") == 0, "relative-image fixture changes guest directory");
  execute("AppStore");
  check(inserted == injector && p::tweak_injected(100), "relative image selects the same managed injector");
  check(idroid::path::chdir("/") == 0, "restore guest directory");
  execute(springboard);
  check(inserted == injector, "SpringBoard is a managed target");
  crash_child();
  crash_child();
  check(p::g->sb_tweak_crashes.load() == 2, "real injected crashes record safe-mode threshold");
  want_managed = false;
  execute(springboard);
  check(inserted.empty() && std::filesystem::is_regular_file(root + "/private/var/idroid/safe-mode.txt"),
        "actual crash threshold enters recoverable safe mode");
  p::g->sb_tweak_crashes.store(0);

  want_managed = false;
  for (const char* safe : {"_SafeMode=1", "_MSSafeMode=1"}) {
    execute(app, {safe});
    check(inserted.empty() && !p::tweak_injected(100), "safe-mode environment disables managed loading");
  }
  const std::string marker = root + "/var/mobile/.eksafemode";
  put_file(marker);
  execute(app);
  check(inserted.empty(), "persistent safe-mode marker disables managed loading");
  unlink(marker.c_str());
  execute(daemon);
  check(inserted.empty(), "unnamed daemon receives no managed injector");
  p::load_tweak_daemons();
  check(p::g->tweak_daemon_count == 1, "daemon list excludes launchd and project helpers");
  want_managed = true;
  execute(daemon);
  check(inserted == injector && p::self().tweak_daemon == 1, "named daemon records crash identity");
  inherited_fork();
  want_managed = false;
  p::g->tweak_daemons[0].crashes.store(p::kTweakDaemonCrashes);
  execute(daemon);
  check(inserted.empty() && !p::self().tweak_daemon, "repeated daemon crashes stop managed injection");
  execute("/sbin/launchd");
  check(inserted.empty(), "launchd never receives managed injection");
  execute("/usr/libexec/idroid-helper");
  check(inserted.empty(), "project helper never receives managed injection");

  put_file(root + "/var/jb/bin/script", "#!/bin/sh -e\nprintf synthetic\n");
  execute("/var/jb/bin/script");
  struct stat expected{};
  stat((root + "/var/jb/bin/sh").c_str(), &expected);
  check(mapped_inode == static_cast<uint64_t>(expected.st_ino), "script maps interpreter inode");
  check(mapped_path == "/private/var/jb/bin/sh", "script image path is canonical interpreter");
  check(stack_args == std::vector<std::string>{"/var/jb/bin/sh", "-e", "/var/jb/bin/script", "tail"},
        "script preserves optional interpreter argument and original tail");

  // A readable interpreter without execute permission must not reach the
  // loader. Use a real host child so the production fatal-exec exit is observed.
  check(chmod((root + "/var/jb/bin/sh").c_str(), 0644) == 0, "make interpreter non-executable");
  const char* denied_args[] = {"/var/jb/bin/script",nullptr};
  const char* denied_env[] = {"TEST=1",nullptr};
  uint64_t denied_call[] = {reinterpret_cast<uint64_t>(denied_args[0]),
                          reinterpret_cast<uint64_t>(denied_args),reinterpret_cast<uint64_t>(denied_env)};
  idroid::trap::Ctx denied_ctx{};
  const auto old_generation = p::g_image_generation;
  const auto old_execs = p::self().execs;
  std::jmp_buf denied_entry;
  entered=&denied_entry;
  if (!setjmp(denied_entry)) {
    const auto rejected = p::execve(denied_ctx,denied_call);
    check(rejected.err == idroid::darwin::EACCES_ && p::g_image_generation == old_generation &&
          p::self().execs == old_execs && mapped_path == "/private/var/jb/bin/sh",
          "execve returns EACCES without retiring the current image");
  } else check(false,"execve returns EACCES without retiring the current image");
  entered=nullptr;
  const auto denied = p::fork();
  check(!denied.err, "fork interpreter permission observer");
  if (!denied.err && denied.v1) { execute("/var/jb/bin/script"); _exit(42); }
  int denied_status = 0;
  const auto denied_host = p::host_pid_of(static_cast<int32_t>(denied.v0));
  if (!denied.err) check(waitpid(denied_host, &denied_status, 0) == denied_host && WIFEXITED(denied_status) &&
                         WEXITSTATUS(denied_status) == 127, "non-executable script interpreter is rejected");
  check(chmod((root + "/var/jb/bin/sh").c_str(), 0755) == 0, "restore executable interpreter");

  // Container-app permission exception must not grant persona changes.
  snprintf(p::self().path,sizeof p::self().path,"/var/containers/Bundle/Application/fixture/Terminal.app/Terminal");
  p::self().cred.ruid=p::self().cred.euid=p::self().cred.svuid=501;
  p::self().cred.rgid=p::self().cred.egid=p::self().cred.svgid=501;
  uint32_t persona[] = {123,0x30000,0,0};
  uint64_t desc[12] = {};
  desc[10]=sizeof persona; desc[11]=reinterpret_cast<uint64_t>(persona);
  int32_t child_pid=0;
  uint64_t spawn_call[] = {reinterpret_cast<uint64_t>(&child_pid),denied_call[0],
                          reinterpret_cast<uint64_t>(desc),denied_call[1],denied_call[2]};
  const auto before_pid=p::g->next_pid;
  const auto persona_rejected=p::posix_spawn(denied_ctx,spawn_call);
  check(persona_rejected.err==idroid::darwin::EPERM_ && p::g->next_pid==before_pid &&
        p::self().cred.euid==501 && p::self().cred.egid==501,
        "rootless child exception retains caller credentials and creates no persona child");
  desc[10]=desc[11]=0;

  // SETEXEC's effective thread cwd must match the CHDIR admission snapshot.
  // Force caller memory to change after admission but before the file action.
  std::filesystem::create_directories(root+"/var/jb/elsewhere");
  put_file(root+"/var/jb/work/script","#!/var/jb/bin/sh\n");
  check(idroid::path::chdir("/")==0 && idroid::path::chdir("/var/jb",true)==0,
        "setexec starts with distinct process and thread cwd");
  unsigned char actions[1048] = {};
  int count=1,type=5;
  memcpy(actions+4,&count,4); memcpy(actions+8,&type,4); strcpy(reinterpret_cast<char*>(actions+16),"work");
  short spawn_flags=0x40;
  desc[1]=reinterpret_cast<uint64_t>(&spawn_flags);
  desc[3]=reinterpret_cast<uint64_t>(actions);
  unsigned char port_actions[32] = {};
  memcpy(port_actions+4,&count,4);
  desc[5]=reinterpret_cast<uint64_t>(port_actions);
  mutable_spawn_action=actions;
  const char* relative_args[]={"script",nullptr};
  spawn_call[1]=reinterpret_cast<uint64_t>("script"); spawn_call[3]=reinterpret_cast<uint64_t>(relative_args);
  std::jmp_buf setexec_entry;
  entered=&setexec_entry;
  if (!setjmp(setexec_entry)) {
    auto result=p::posix_spawn(denied_ctx,spawn_call);
    (void)result; check(false,"SETEXEC reaches the admitted interpreter");
  }
  entered=nullptr;
  mutable_spawn_action=nullptr;
  check(!strcmp(reinterpret_cast<char*>(actions+16),"elsewhere") &&
        !strcmp(idroid::path::cwd(),"/private/var/jb/work"),
        "owned file actions preserve admission when caller memory changes");
  check(mapped_path=="/private/var/jb/bin/sh" &&
        !strcmp(idroid::path::cwd(),"/private/var/jb/work") &&
        !strcmp(idroid::path::cwd(),idroid::path::process_cwd()),
        "SETEXEC consumes the thread cwd before relative CHDIR and interpreter entry");
  check(idroid::path::chdir("/")==0,"restore cwd after real SETEXEC");

  p::g_tweaks_enabled = false;
  execute(app);
  check(inserted.empty() && !p::tweak_injected(100) && !relaxed(), "same-path new exec clears managed snapshot");
  check(entry_observations >= 15, "all managed cases inspect publication before subsystem reset");
  std::filesystem::remove_all(root);
  printf("rootless exec: %s\n", failures ? "FAILED" : "passed");
  return failures != 0;
}
