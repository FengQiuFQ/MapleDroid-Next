// SPDX-License-Identifier: GPL-3.0-or-later

// Guest processes: one host process each. The process table lives in the shared arena;
// guest pids are this kernel's own (launchd is 1), mapped to host pids.
#pragma once
#include <cstddef>
#include <cstdint>

#include <atomic>
#include <string>

#include "cred.h"
#include "trap.h"

namespace idroid::proc {

// Sets up the process table with the first process (pid 1, task 0).
void init_first(int32_t pid);
int32_t self_pid();

// Private UDP clients may keep any existing 16-bit port when converted.
inline constexpr size_t kLoopbackPorts = 1u << 16;

// A kernel object shared by every process, created in the first one (names in proc.cpp).
void* shared_slot(const char* name, size_t size);

// EVFILT_PROC: a shared word bumped (and futex-woken) on every exec, fork and exit, and a
// process's counters. False if there is no such process.
std::atomic<uint32_t>* events_word();
bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status);

// Record the executable identity and retain a private descriptor for csops.
// host_out has path::kMax bytes. The caller owns the returned mapping fd.
// On failure return a negative Darwin errno and retain the path for diagnostics.
// When requested, select the automatic libraries once and publish that
// decision with the image; the caller uses the same list for its stack.
int record_exec_image(const char* guest_path, char* host_out, std::string* inject_libs = nullptr,
                      bool managed_tweak = false, uint8_t tweak_daemon_id = 0);

// The location reader entitlement is cached only for this image.
bool location_reader();
// An explicit container wins over CFFIXED_USER_HOME, then HOME.
const char* spawn_home(const char* explicit_path, const char* const* envp);

// argv and envp are host snapshots. For guest launches, append points at
// the reserved end of envp for options selected after the child's file actions.
[[noreturn]] void exec_image(const char* path, const char* const* argv, const char* const* envp,
                             char** append = nullptr, const char* spawn_container = nullptr);

// The guest process is ending (exit or a fatal signal): release its kernel objects.
void on_exit(int status);
// Records a suspected culprit tweak .dylib from a SpringBoard crash backtrace (or loaded list)
// so the safe-mode fallback notice can report which tweak to remove in Sileo.
void note_tweak_culprit(const char* dylib_name, bool from_backtrace);

// Does not return on a thread of a process that another of its threads is ending.
void stay_if_ending();

trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a);
trap::Sys execve(trap::Ctx& c, const uint64_t* a);
trap::Sys fork();
trap::Sys wait4(trap::Ctx& c, const uint64_t* a);
trap::Sys kill(trap::Ctx& c, const uint64_t* a);
trap::Sys getppid();
// The canonical guest path of a process's executable (false: no such process).
bool path_of(int32_t pid, char* out, size_t cap);
// The file a process's executable was mapped from at exec. XNU ties a process's code
// signature to that file (its vnode), not to whatever its path names later: an app
// reinstalled while it runs keeps the old build's signature until it exits. The process
// holds a host descriptor on the file (fd, in host process host_pid; -1: none), so another
// process can still read it once the path names another file. ino 0: not known (the
// process has not entered an image yet).
struct ExecImage {
  uint64_t dev, ino, size;
  int64_t mtime_ns;
  int32_t host_pid;
  int32_t fd;
  bool auto_dyld_inject;  // selected for this image, not the current files at its path
  bool managed_tweak_inject;  // the opt-in injector selected for this same image
};
// The guest path and the image of a process's executable (false: no such process).
bool image_of(int32_t pid, char* path, size_t cap, ExecImage* out);
// Whether fd is the descriptor this process holds on its executable: the guest's close,
// dup2 and spawn file actions leave it alone.
bool is_image_fd(int fd);
int32_t ppid_of(int32_t pid);
// Default process group for launchd (pid 1).
inline constexpr int32_t kProcessGroup = 1;
trap::Sys setsid();
trap::Sys getsid(int32_t pid);
trap::Sys setpgid(int32_t pid, int32_t pgid);
trap::Sys getpgid(int32_t pid);
int32_t pgid_of(int32_t pid);
int32_t host_pgid_of_guest(int32_t guest_pgid);
int32_t guest_pgid_of_host(int32_t host_pgid);
// The task index of a live process (-1: none or exited).
int task_of_pid(int32_t pid);  // -1: no such process
int32_t host_pid_of(int32_t pid);  // -1: no such process
int32_t guest_pid_of(int32_t host_pid);  // -1: not a guest process
int32_t guest_pid_of_signal_safe(int32_t host_pid);  // lock-free scan safe inside signal handlers
void reap_auto_reaped_children();  // reap zombies when guest sets SIGCHLD SIG_IGN/SA_NOCLDWAIT
bool take_child_exited();          // lock-free check-and-clear of child-exited flag for self
// The guest's memorystatus level under host memory pressure (see proc.cpp: shed_under_pressure).
// Publish the percentage and the validity of the latest poll together.
struct MemoryPressure {
  int16_t level;
  bool incomplete;

  MemoryPressure sample(long total_kb, long avail_kb) const {
    if (total_kb <= 0 || avail_kb < 0 || avail_kb > total_kb) return {level, true};
    return {static_cast<int16_t>(static_cast<__int128>(avail_kb) * 100 / total_kb), false};
  }
};
MemoryPressure memory_pressure();
inline int32_t memorystatus_level() { return memory_pressure().level; }
bool host_mem_available_bytes(uint64_t* out);
// True for core iOS/macOS system daemons that shed_under_pressure() must never kill.
bool is_protected_daemon(const char* path);
// Finds children of this process that died without saying so (see proc.cpp). Returns
// whether it has children that run.
bool poll_children();
// The host pids of the guest processes that run (up to cap). Returns how many.
int host_pids(int32_t* out, int cap);
inline constexpr int kMaxProcs = 512;
// Snapshot the live guest PIDs for proc_listpids(PROC_ALL_PIDS).
int guest_pids(int32_t (&out)[kMaxProcs]);
// Snapshot live guest PIDs matching a proc_listpids filter (ALL/PGRP/UID/RUID/PPID).
int filter_pids(int type, uint32_t arg, int32_t (&out)[kMaxProcs]);

struct Memory {
  uint64_t size, resident, peak, anon, file, swap, locked, csw;
  uint64_t footprint() const { return anon + swap; }
};
// Sum of non-PROT_NONE mappings within the guest address range (excludes ikernel's reservation).
uint64_t guest_vsize(int host_pid);
bool memory(int host_pid, Memory& out, bool want_vsize = false);
struct DiskIO {
  uint64_t read, written;
};
DiskIO disk_io(int host_pid);

// Track the process-wide virtual working directory in the shared process table for cross-process queries.
void set_cwd(const char* guest_cwd);
bool cwd_of(int32_t pid, char* out, size_t cap);

bool coalition_of_pid(int32_t pid, uint64_t (&ids)[2]);
struct CoalitionEntry {
  uint64_t id;
  uint32_t type;
  uint32_t tasks;
};
int list_coalitions(int type, bool own_only, uint32_t euid, CoalitionEntry* out, int max_out);
int coalition_pids(uint64_t cid, bool own_only, uint32_t euid, int32_t* out, int max_out, bool* exists_any = nullptr);

struct Transfers {
  std::atomic<uint64_t> reads, writes, read_bytes, written_bytes;
  std::atomic<uint64_t> received, sent, packets_in, packets_out;
  std::atomic<uint64_t> lo_received, lo_sent, lo_packets_in, lo_packets_out;
};
Transfers& transfers();

// Record a guest TCP/UDP socket transfer for interface counters (en0 vs lo0) and per-process stats.
void record_net(bool tcp, bool send, bool loopback, uint64_t bytes, uint64_t packets);

struct NetSnapshot {
  int32_t pid;
  uint32_t uid;
  char comm[17];
  uint64_t tcp_rx_bytes, tcp_tx_bytes, tcp_rx_packets, tcp_tx_packets;
  uint64_t udp_rx_bytes, udp_tx_bytes, udp_rx_packets, udp_tx_packets;
};
int snapshot_net(NetSnapshot* out, int max_out);
uint64_t start_abstime_of(int32_t pid);

// This process's credentials (XNU keeps them per process, across fork and exec).
struct Cred {
  uint32_t ruid, euid, svuid, rgid, egid, svgid;
};
// The calling thread's: the process's, unless the thread has assumed another identity
// (settid, pthread_setugid_np), which then is what it acts as.
Cred& cred();
bool set_ids(bool gid, idroid::cred::Which which, uint32_t a, uint32_t b, Cred* result);
inline constexpr uint32_t kAuthIdNone = UINT32_MAX - 100;  // Darwin KAUTH_UID_NONE / KAUTH_GID_NONE
// settid: the calling thread takes uid/gid as its identity, or goes back to the
// process's when uid is kAuthIdNone. Returns 0 or a Darwin errno.
int assume_identity(uint32_t uid, uint32_t gid);
// Whether the calling thread acts as an identity it assumed (settid), not as its process.
bool assumed_identity();
// --guest-env KEY=VALUE: added to the environment of every program spawned or exec'd that
// --only names (debugging: OS_ACTIVITY_DT_MODE=1 sends os_log to stderr, which the trap log
// shows); --system-env KEY=VALUE: added to every program's, whatever --only names (what the
// system needs to run, such as the GPU's settings). g_guest_env_all marks the second kind.
extern const char* g_guest_env[16];
extern bool g_guest_env_all[16];
extern int g_nguest_env;
extern bool g_sileo_enabled;  // read-only boot decision for the installer
extern bool g_tweaks_enabled;
// --refresh HZ, as the variable Core Animation reads its display's beat from (null: none):
// added to the environment of every program.
extern const char* g_panel_env;
// The persona a process runs in (kNoPersona: none, or no such process): the one it was
// spawned into, or its parent's. A process no spawn put into one is in none on the phone's
// root, as this kernel has always answered there, and in the system persona on any other
// (the watch's): its containermanagerd refuses a client that is in no persona. The one answer
// for every caller, persona(2) and the task's bank voucher alike.
inline constexpr uint32_t kNoPersona = 0xffffffffu;
inline constexpr uint32_t kSystemPersona = 99;  // PERSONA_SYSTEM_UID
uint32_t persona_of_pid(int32_t pid);
// The audit session id (au_asid_t) of this process or another (default 100000).
int32_t asid();
void set_asid(int32_t id);
int32_t asid_of_pid(int32_t pid);
bool audit_session_in_use(int32_t asid);
// Whether a sandbox profile has been applied to a process (at spawn, or by itself).
void set_sandboxed();
bool sandboxed(int32_t pid);
// Whether the managed opt-in ElleKit tweak injector was applied to this process by ikernel.
bool tweak_injected(int32_t pid);
// Once, in the first process and after init_first: reads the daemons tweaks ask to be loaded
// into (with --tweaks; /System/Library/Caches/idroid/tweak-daemons, which fwprep writes).
void load_tweak_daemons();
// The sandbox data container path of a process (empty if uncontainerized).
void set_container(int32_t pid, const char* path);
bool container_of_pid(int32_t pid, char* out, size_t cap);
// Per-task dyld_all_image_infos for SET_DYLD_IMAGES and TASK_DYLD_INFO.
bool update_dyld_info(uint64_t addr, uint64_t size);
bool dyld_info_of_pid(int32_t pid, uint64_t* addr, uint64_t* size);
// A targeted sandbox container extension takes effect only when the recipient consumes it.
void issue_container(int32_t pid, const char* path);
void consume_container(const char* path);
// Another process's credentials (false: no such process).
bool cred_of_pid(int32_t pid, Cred* out);
// What sysctl's KERN_PROC_PID reports of a process, read at once (false: no such process).
// An exited one stays in the table until its parent reaps it.
struct Info {
  char comm[17];  // the executable's name (p_comm)
  int32_t ppid;
  Cred cred;
  bool exited;
};
bool info_of_pid(int32_t pid, Info* out);
trap::Sys suspend_resume(int32_t pid, bool suspend);
// task_suspend/task_resume on a task port (MIG), by task index.
int task_suspend_resume(int task, bool suspend);

int darwin_signal_to_linux(int sig);
int linux_signal_to_darwin(int sig);

}  // namespace idroid::proc
