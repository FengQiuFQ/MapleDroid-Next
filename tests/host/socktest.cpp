// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the guest's MSG_OOB through kernel/bsd_net.cpp (built for Android, run on
// the device, or on arm64 Linux): Darwin's MSG_OOB is 0x1, as Linux's is, but the guest's
// send/receive flags are translated one by one and it was not among them, so a recv that
// asked for the urgent byte got ordinary stream data instead. Over a loopback TCP
// connection an urgent byte and a normal one are sent, and the guest's recv(MSG_OOB) must
// return the urgent one, as XNU's does.
//   scripts/test-host.sh
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include "../../kernel/gen/trap_names.inc"
#include "../../kernel/commpage.h"
#include "../../kernel/darwin.h"
#include "../../kernel/identity.h"
#include "../../kernel/log.h"
#include "../../kernel/network_route.h"
#include "../../kernel/path.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"
#include "../../kernel/trap.h"
#include "../../kernel/vm.h"

static std::string test_root = "/";
static uint32_t route_addr;  // the IPv4 source address, 0 when there is no route
static int route_source = -1;
static bool limited_probe, lazy_epoll;
static int probe_epoll = -1;
static uint64_t mock_time = 1000;
static std::string store_rows;
static bool resolver_signal_pending;

namespace idroid {
char g_exe_path[path::kMax] = "/data/local/tmp/idroid/socktest";
uint32_t g_log_mask = 0;
ThreadHost* current_thread() { return nullptr; }
bool guest_signal_has_pending(ThreadHost*) { return resolver_signal_pending; }
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (!strncmp(fmt, "store-net ", 10)) {
    char row[80];
    vsnprintf(row, sizeof row, fmt, ap);
    va_end(ap);
    store_rows += row;
    store_rows += '\n';
    errno = EIO;
    return;
  }
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  abort();
}
namespace path {
const char* root() { return test_root.c_str(); }
const char* shm_dir() { return test_root == "/" ? "/unused" : test_root.c_str(); }
size_t root_len() { return 1; }
int resolve(const char* guest, bool, char* host_out, char*, const char*, bool) {
  snprintf(host_out, kMax, "%s", guest);
  return 0;
}
}  // namespace path
namespace memobj {
bool prepare_write(uint64_t, uint64_t) { return false; }
}  // namespace memobj
namespace kevent {
bool watch_network(int fd) {
  if (lazy_epoll && probe_epoll < 0) probe_epoll = epoll_create1(EPOLL_CLOEXEC);
  route_source = fd;
  return true;
}
void wake_timers() {}
void socket_waiting(int) {}
void socket_ready(int) {}
void socket_connecting(int) {}
void fd_replaced(int) {}
}  // namespace kevent
// bsd_net.cpp asks torch whether a socket fd is a writable /dev/idroid-torch descriptor, to
// refuse SCM_RIGHTS of its opener-scoped write access (kernel/torch.cpp). This test is not of
// torch, and no /dev/idroid-torch is opened here, so neither answer ever matches.
namespace torch {
bool is_inherited_writable(int) { return false; }
bool is_writable_fd(int) { return false; }
}  // namespace torch
namespace wifi {
bool enabled() { return false; }
int open_kev_socket() { return -1; }
void on_fd_closed(int) {}
}  // namespace wifi
namespace commpage {
uint64_t absolute_time() { return mock_time; }
}  // namespace commpage
namespace identity {
bool ios() { return false; }
}  // namespace identity
namespace proc {
void* shared_slot(const char* name, size_t size) {
  // The first listener binds before fork, as the kernel creates its shared slots before fork.
  static const size_t bytes = size;
  static void* slot = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  if (slot == MAP_FAILED || strcmp(name, "loopback") || size != bytes) abort();
  return slot;
}
Cred& cred() {
  static Cred c{};
  return c;
}
int32_t self_pid() { return 10; }
int32_t guest_pid_of(int32_t host_pid) { return host_pid == getpid() ? self_pid() : -1; }
uint64_t start_abstime_of(int32_t) { return 500; }
int snapshot_net(NetSnapshot* out, int max_out) {
  if (!out || max_out < 1) return 0;
  NetSnapshot s{};
  s.pid = 42;
  s.uid = 501;
  snprintf(s.comm, sizeof s.comm, "demo");
  s.tcp_rx_bytes = 2048;
  s.tcp_tx_bytes = 512;
  s.tcp_rx_packets = 2;
  s.tcp_tx_packets = 1;
  out[0] = s;
  return 1;
}
}  // namespace proc
}  // namespace idroid

namespace idroid::trap {
bool net_call(int n, const uint64_t* a, Sys* out);
Sys resolve4(const uint64_t* a);
int net_lo_closing(int fd);
void net_lo_closed(int port);
uint32_t net_ipv4_source() {
  if (limited_probe) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    close(fd);
  }
  return route_addr;
}
bool copy_in(void* dst, uint64_t src, size_t n) {
  if (!vm::range_in_guest(src, n)) return false;
  iovec local{dst, n}, remote{reinterpret_cast<void*>(src), n};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}
bool copy_out(uint64_t dst, const void* src, size_t n) {
  if (!vm::range_in_guest(dst, n)) return false;
  iovec local{const_cast<void*>(src), n}, remote{reinterpret_cast<void*>(dst), n};
  return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}
}

using namespace idroid;
using namespace idroid::gen;

// The guest's memory is the host's here, at an address in the guest range.
static uint8_t* gmem;
static uint64_t G(size_t off) { return reinterpret_cast<uint64_t>(gmem + off); }
template <typename T>
static T* P(size_t off) { return reinterpret_cast<T*>(gmem + off); }

constexpr size_t kLen = 256, kAddr = 512, kPeer = 1024, kData = 1536;
static int failures;

static void check(const char* what, bool ok) {
  printf("%s: %s\n", what, ok ? "ok" : "FAILED");
  if (!ok) ++failures;
}

static bool guest_map() {
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
  const uint64_t hints[] = {vm::kGuestLo, vm::kGuestLo + (1ull << 32), vm::kGuestLo + (1ull << 33)};
  for (uint64_t hint : hints) {
    void* p = mmap(reinterpret_cast<void*>(hint), 1 << 20, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != MAP_FAILED) {
      gmem = static_cast<uint8_t*>(p);
      return true;
    }
  }
  perror("mmap guest memory");
  return false;
}

static trap::Sys call(int n, std::initializer_list<uint64_t> args) {
  uint64_t a[8] = {};
  size_t i = 0;
  for (uint64_t v : args) a[i++] = v;
  trap::Sys r;
  if (!trap::net_call(n, a, &r)) return trap::Sys::fail(-1);
  return r;
}

// Darwin's sockaddr_in: a length byte, a family byte, then the port and address, the
// same as the host's after those two.
static void darwin_in(size_t off, uint16_t port, uint32_t addr) {
  uint8_t* p = gmem + off;
  memset(p, 0, 16);
  p[0] = 16;
  p[1] = 2;
  memcpy(p + 2, &port, 2);
  memcpy(p + 4, &addr, 4);
}

static bool readable(int fd, int ms = 0) {
  pollfd p{fd, POLLIN, 0};
  return poll(&p, 1, ms) == 1 && (p.revents & POLLIN);
}

// Stop the old owner between the stale probe and unlink. Give the replacement
// a chance to bind, but release the old owner if the replacement waits for it.
static int closing_gate = -1;
static bool wait_for_delivery, delivered_in_time;
extern "C" int __real_unlink(const char*);
extern "C" int __wrap_unlink(const char* path) {
  if (closing_gate >= 0) {
    if (write(closing_gate, "x", 1) != 1) _exit(2);
    if (wait_for_delivery) {
      char done;
      delivered_in_time = readable(closing_gate, 3000) && read(closing_gate, &done, 1) == 1 && done == 'p';
    } else {
      readable(closing_gate, 250);
    }
  }
  return __real_unlink(path);
}

static void loopback_handoff(bool other_port = false) {
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char dir[4096];
  snprintf(dir, sizeof dir, "%s/idroid-loopback-XXXXXX", tmp);
  if (!mkdtemp(dir)) { check("loopback temporary directory", false); return; }
  test_root = dir;
  darwin_in(kAddr, htons(other_port ? 54 : 53), htonl(INADDR_LOOPBACK));
  auto claim = [](int fd) { return call(B_bind, {uint64_t(fd), G(kAddr), 16}).err; };
  auto retire = [](int fd) {
    int port = trap::net_lo_closing(fd);
    close(fd);
    trap::net_lo_closed(port);
  };
  int old = socket(AF_INET, SOCK_DGRAM, 0), next = socket(AF_INET, SOCK_DGRAM, 0);
  check("private UDP listener", claim(old) == 0);
  int alias = dup(old);
  retire(old);
  check("duplicate keeps port busy", alias >= 0 && claim(next) == darwin::err(EADDRINUSE));
  int port = trap::net_lo_closing(alias);
  close(alias);
  int gate[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, gate)) abort();
  pid_t child = fork();
  if (child < 0) abort();
  if (!child) {
    close(gate[0]);
    closing_gate = gate[1];
    wait_for_delivery = other_port;
    trap::net_lo_closed(port);
    _exit(other_port && !delivered_in_time ? 1 : 0);
  }
  close(gate[1]);
  char marker;
  check("old UDP owner about to unlink", readable(gate[0], 3000) &&
        recv(gate[0], &marker, 1, MSG_DONTWAIT) == 1 && marker == 'x');
  int client = socket(AF_INET, SOCK_DGRAM, 0);
  auto delivered = [&](char query) {
    gmem[kData] = query;
    auto sent = call(B_sendto, {uint64_t(client), G(kData), 1, 0, G(kAddr), 16});
    char byte;
    return !sent.err && sent.v0 == 1 && recv(next, &byte, 1, MSG_DONTWAIT) == 1 && byte == query;
  };
  int status;
  darwin_in(kAddr, htons(53), htonl(INADDR_LOOPBACK));
  check("private UDP retry binds", claim(next) == 0);
  if (other_port) {
    // Port 54's closer must see the acknowledgement before it unlinks. The
    // timeout only breaks a deadlock; late delivery after release is a failure.
    bool received = delivered('P');
    retire(client);
    retire(next);
    if (received) send(gate[0], "p", 1, MSG_NOSIGNAL);
    close(gate[0]);
    check("private UDP delivery and close while another port waits",
          waitpid(child, &status, 0) == child && status == 0 && received);
    check("private UDP names removed", rmdir(dir) == 0);
    test_root = "/";
    return;
  }
  close(gate[0]);
  check("old UDP owner finished", waitpid(child, &status, 0) == child && status == 0);
  trap::net_lo_closed(port);  // duplicate cleanup after replacement
  check("private UDP retry receives after old cleanup", delivered('Q'));
  retire(next);

  // Process death leaves a name but no socket. Reuse the client across restart.
  child = fork();
  if (child < 0) abort();
  if (!child) _exit(claim(socket(AF_INET, SOCK_DGRAM, 0)) == 0 ? 0 : 1);
  check("UDP listener exited without cleanup", waitpid(child, &status, 0) == child && status == 0);
  next = socket(AF_INET, SOCK_DGRAM, 0);
  check("private UDP receives after restart", claim(next) == 0 && delivered('R'));
  retire(client);
  retire(next);
  check("private UDP names removed", rmdir(dir) == 0);
  test_root = "/";
}

// Publish the same rename as Android's NetworkLink. Stand in for epoll_main
// by dispatching the actual inotify event; no guest NECP call is involved.
static bool publish_route(bool up, uint32_t addr = 0x0a000001, uint32_t flags = 1, uint32_t gateway = 0,
                          bool live = true) {
  std::string file = test_root + "/../network-v4";
  std::string tmp = file + ".tmp";
  int fd = open(tmp.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (fd < 0) return false;
  const uint32_t entry[] = {htonl(addr), htonl(0xffffff00), htonl(gateway), htonl(flags)};
  bool written = !up || write(fd, entry, sizeof entry) == sizeof entry;
  close(fd);
  if (!written) return false;
  route_addr = up && live ? htonl(addr) : 0;
  if (rename(tmp.c_str(), file.c_str())) return false;
  if (route_source < 0) return true;  // initial publication
  if (!readable(route_source, 1000)) return false;
  trap::necp_route_event();
  return true;
}

static void spawn_net_fds() {
  auto ctl = call(B_socket, {32, SOCK_DGRAM, 2});
  auto necp = call(B_necp_open, {});
  int gate[2];
  if (ctl.err || necp.err || pipe(gate)) abort();
  int control = int(ctl.v0), original = int(necp.v0), alias = dup(original);
  if (alias < 0 || alias >= 1024) abort();
  trap::necp_duplicated(original, alias);
  trap::necp_before_fork();
  pid_t child = fork();
  trap::necp_after_fork();
  if (child == 0) {
    // Wait for the parent to retire its own records before taking the snapshot.
    close(gate[1]);
    char byte;
    if (read(gate[0], &byte, 1) != 0) _exit(1);
    trap::necp_reset(trap::NecpReset::Spawn);
    // Reuse clears the inert bit but leaves the control's peer record behind.
    close(control);
    auto reused = call(B_socket, {1, SOCK_DGRAM, 0});
    if (reused.err || reused.v0 != ctl.v0 || close(control)) _exit(2);
    trap::SpawnNetFds network;
    network.snapshot();
    for (int fd = 0; fd < 1024; ++fd)
      if (network.contains(fd) != (fd == control || fd == alias)) _exit(3);
    trap::net_fd_closed(control);
    trap::net_fd_closed(alias);
    close(alias);
    network.snapshot();
    for (int fd = 0; fd < 1024; ++fd)
      if (network.contains(fd)) _exit(4);
    _exit(0);
  }
  for (int fd : {control, original, alias}) {
    trap::net_fd_closed(fd);
    close(fd);
  }
  close(gate[0]);
  close(gate[1]);
  int status;
  check("spawn tracks stale control and NECP alias, not CLOFORK or retired records",
        child > 0 && waitpid(child, &status, 0) == child && status == 0);
}

static void necp_monitor() {
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char dir[4096];
  snprintf(dir, sizeof dir, "%s/idroid-necp-XXXXXX", tmp);
  if (!mkdtemp(dir)) { check("NECP temporary directory", false); return; }
  test_root = std::string(dir) + "/root";
  check("NECP offline network", mkdir(test_root.c_str(), 0700) == 0 && publish_route(false));
  const uint8_t params[] = {250, 4, 0, 0, 0, 0, 0, 0, 0};
  memcpy(gmem + kData, params, sizeof params);
  auto add = [](int fd) {
    return !call(B_necp_client_action, {uint64_t(fd), 1, G(kAddr), 16, G(kData), 9}).err;
  };
  auto consume = [](int fd, bool up, uint32_t* generation = nullptr) {
    // COPY_UPDATED_RESULT, wildcard. The first TLV holds the path flags.
    memset(gmem + kPeer, 0, 16);
    auto result = call(B_necp_client_action, {uint64_t(fd), 16, G(kPeer), 16, G(2048), 256});
    if (result.err || result.v0 < 9 || gmem[2048] != 7) return false;
    uint32_t flags = 0;
    memcpy(&flags, gmem + 2053, 4);
    if (!!(flags & 0x20) != up || !!(flags & 0x100000) != up) return false;
    if (generation) {
      // The final TLV is INTERFACE {generation, index} when satisfied.
      if (result.v0 < 13 || gmem[2048 + result.v0 - 13] != 8) return false;
      memcpy(generation, gmem + 2048 + result.v0 - 8, 4);
    }
    return true;
  };
  auto details = [](int fd, uint32_t type, uint32_t flags, uint32_t generation = 0) {
    *P<uint32_t>(kPeer) = 4;
    auto result = call(B_necp_client_action, {uint64_t(fd), 9, G(kPeer), 4, G(2048), 48});
    return !result.err && !memcmp(gmem + 2048, "en0", 4) && *P<uint32_t>(2048 + 24) == 4 &&
           *P<uint32_t>(2048 + 32) == type && *P<uint32_t>(2048 + 40) == flags &&
           (!generation || *P<uint32_t>(2048 + 28) == generation);
  };
  auto a = call(B_necp_open, {}), b = call(B_necp_open, {});
  int first = int(a.v0), second = int(b.v0);
  check("NECP clients on two descriptors", !a.err && !b.err && add(first) && add(first) && add(second));
  std::string original = g_exe_path;
  strcpy(g_exe_path, "/Applications/AppStore.app/AppStore");
  g_log_mask = static_cast<uint32_t>(Log::kStoreNet);
  memset(gmem + kPeer, 0, 16);
  check("Store ignores short NECP output",
        call(B_necp_client_action, {uint64_t(first), 16, G(kPeer), 16, G(2048), 8}).err == darwin::EINVAL_ &&
        store_rows.empty());
  check("NECP initial results drained", consume(first, false) && readable(first) &&
        consume(first, false) && consume(second, false) && !readable(first) && !readable(second));
  check("Store sees delivered offline paths",
        store_rows == "store-net 1 1 0 1\nstore-net 1 1 0 2\nstore-net 1 1 0 3\n");
  store_rows.clear();
  check("NECP offline en0 has no routed or DNS flags", details(first, 0, 0));
  check("NECP idle monitors wake on reconnect", publish_route(true) && readable(first) && readable(second));
  check("NECP legacy record has a route but no transport", details(first, 0, 0x1400));
  check("NECP all clients get the new route", consume(first, true) && readable(first) &&
        consume(first, true) && consume(second, true) && !readable(first) && !readable(second));
  check("Store sees satisfied and global internet together",
        store_rows == "store-net 1 1 3 4\nstore-net 1 1 3 5\nstore-net 1 1 3 6\n");
  g_log_mask = 0;
  strcpy(g_exe_path, original.c_str());
  store_rows.clear();
  check("NECP same route stays quiet", publish_route(true) && !readable(first) && !readable(second));
  check("NECP a new source on the same route wakes clients",
        publish_route(true, 0x0a000002) && readable(first) && readable(second));
  check("NECP all clients get the route's new source", consume(first, true) && readable(first) &&
        consume(first, true) && consume(second, true) && !readable(first) && !readable(second));
  // Keep the live source fixed throughout. The default bit is independent of
  // the transport, metering and host interface index in NetworkLink's last word.
  constexpr uint32_t ip = 0x0a000002, wifi = 0x0727, mobile = 0x076d;
  auto change = [&](uint32_t flags, bool up, uint32_t gateway = 0, uint32_t* generation = nullptr) {
    return publish_route(true, ip, flags, gateway) && readable(first) && readable(second) &&
           consume(first, up, generation) && consume(first, up) && consume(second, up) &&
           !readable(first) && !readable(second);
  };
  uint32_t before = 0, after = 0;
  check("NECP Wi-Fi default", change(wifi, true, 0, &before) && before && details(first, 3, 0x1400, before));
  check("Wi-Fi medium follows the control bridge", trap::network_route().media(true) == 0x80 &&
        trap::network_route().media(false) == 0x20);
  check("NECP metered cellular replaces Wi-Fi at the same address and index",
        change(mobile, true, 0, &after) && after && after != before && details(first, 5, 0x1401, after));
  check("cellular carries data with the Wi-Fi bridge enabled", trap::network_route().media(true) == 0x20);
  check("NECP repeat mobile snapshot stays quiet", publish_route(true, ip, mobile) &&
        !readable(first) && !readable(second));
  constexpr uint32_t registered = mobile | 0x80;
  check("NECP PS confirmation changes generation, not transport or cost",
        change(registered, true, 0, &before) && before != after && details(first, 5, 0x1401, before));
  check("NECP repeated PS confirmation stays quiet",
        publish_route(true, ip, registered) && !readable(first) && !readable(second));
  check("NECP PS withdrawal leaves the same live route satisfied",
        change(mobile, true, 0, &after) && after != before && details(first, 5, 0x1401, after));
  check("NECP PS recovery at unchanged address and index wakes all clients",
        change(registered, true, 0, &before) && before != after && details(first, 5, 0x1401, before));
  // The live source can disappear before NetworkLink clears network-v4.
  // A probe miss alone must not churn clients while the publication matches.
  route_addr = 0;
  trap::necp_route_tick();
  check("NECP short probe miss with matching PS stays quiet", !readable(first) && !readable(second));
  check("NECP PS withdrawal during route grace leaves the path satisfied",
        publish_route(false) && readable(first) && readable(second) &&
        consume(first, true, &after) && consume(first, true) && consume(second, true) &&
        after != before && details(first, 5, 0x1401, after));
  check("NECP duplicate withdrawal during grace stays quiet",
        publish_route(false) && !readable(first) && !readable(second));
  check("NECP panel alone cannot restore PS during grace",
        publish_route(true, ip, registered, 0, false) && !readable(first) && !readable(second));
  check("NECP same-source PS recovery within grace wakes all clients",
        change(registered, true, 0, &before) && before != after && details(first, 5, 0x1401, before));
  check("NECP another interface cannot retain PS on the cached route",
        publish_route(true, ip, registered + 0x100, 0, false) &&
        consume(first, true, &after) && consume(first, true) && consume(second, true) &&
        after != before && details(first, 5, 0x1401, after));
  check("NECP PS source returns after interface mismatch", change(registered, true));
  check("NECP reset observation", change(mobile, true));
  check("NECP cost alone changes", change(0x072d, true) && details(first, 5, 0x1400));
  check("NECP host index alone changes", change(0x082d, true));
  check("NECP flags without default do not satisfy", change(0x082c, false) && details(first, 5, 0));
  check("NECP VPN does not imply Wi-Fi or cellular", change(0x0805, true) && details(first, 0, 0x1400));
  check("NECP Ethernet path", change(0x0815, true) && details(first, 2, 0x1400));
  check("NECP return to Wi-Fi", change(wifi, true, 0x0a000001) && details(first, 3, 0x1400));
  check("returning to Wi-Fi restores its medium", trap::network_route().media(true) == 0x80);
  check("NECP next hop alone changes", change(wifi, true, 0x0a000003));
  check("NECP metered Wi-Fi", change(0x0767, true, 0x0a000003) && details(first, 3, 0x1401));

  auto late = call(B_necp_open, {});
  int third = int(late.v0);
  check("NECP late subscriber sees the same interface generation", !late.err && add(third) &&
        consume(third, true, &after) && details(first, 3, 0x1401, after) && !readable(first));
  trap::net_fd_closed(third);
  close(third);
  // Only the duplicate survives in the child. Let it catch a handover
  // before the parent dispatches its own notification on both descriptors.
  int alias = dup(first);
  if (alias >= 0) trap::necp_duplicated(first, alias);
  trap::necp_before_fork();
  pid_t switching = fork();
  trap::necp_after_fork();
  if (switching == 0) {
    trap::necp_reset(trap::NecpReset::Fork);
    _exit(publish_route(true, ip, mobile) && readable(alias) ? 0 : 1);
  }
  int switched = 0;
  check("NECP child observes handover on inherited alias", switching > 0 &&
        waitpid(switching, &switched, 0) == switching && WIFEXITED(switched) && WEXITSTATUS(switched) == 0 &&
        readable(first) && readable(route_source, 1000));
  trap::necp_route_event();
  check("NECP parent reports same generation after shared handover", consume(first, true, &before) &&
        consume(first, true) && consume(second, true, &after) && before == after && details(first, 5, 0x1401, after));
  // The child can observe and drain a withdrawal before the parent
  // processes the panel's next rename. Only the alias is shared.
  check("NECP confirm PS before fork", change(registered, true));
  route_addr = 0;
  trap::necp_before_fork();
  pid_t withdrawing = fork();
  trap::necp_after_fork();
  if (withdrawing == 0) {
    trap::necp_reset(trap::NecpReset::Fork);
    _exit(publish_route(false) && consume(alias, true) && consume(alias, true) && !readable(alias) ? 0 : 1);
  }
  check("NECP child drains shared PS withdrawal", withdrawing > 0 &&
        waitpid(withdrawing, &switched, 0) == withdrawing && WIFEXITED(switched) && WEXITSTATUS(switched) == 0);
  check("NECP stale parent cannot restore shared PS from panel alone",
        publish_route(true, ip, registered, 0, false) && !readable(first) &&
        consume(second, true, &after) && details(first, 5, 0x1401, after));
  check("NECP live source restores PS across descriptors after fork", change(registered, true));
  check("NECP withdraw before child recovery", publish_route(false) &&
        consume(first, true) && consume(first, true) && consume(second, true));
  trap::necp_before_fork();
  pid_t recovering = fork();
  trap::necp_after_fork();
  if (recovering == 0) {
    trap::necp_reset(trap::NecpReset::Fork);
    _exit(publish_route(true, ip, registered) && consume(alias, true) && consume(alias, true) &&
          !readable(alias) ? 0 : 1);
  }
  check("NECP child drains live PS recovery", recovering > 0 &&
        waitpid(recovering, &switched, 0) == recovering && WIFEXITED(switched) && WEXITSTATUS(switched) == 0);
  trap::necp_route_event();
  check("NECP stale parent preserves child recovery during grace",
        !readable(first) && consume(second, true, &after) && details(first, 5, 0x1401, after));
  route_addr = htonl(ip);
  trap::necp_route_tick();
  check("NECP parent live probe agrees with child recovery", !readable(first) && !readable(second));
  // Pin the parent's open panel file across a rename. The FIFO returns the
  // old record only after the child has updated and drained the shared alias.
  // The second descriptor belongs to the parent alone.
  auto during_read = [&](bool recover) {
    int gate[2];
    if (pipe(gate)) abort();
    route_addr = 0;
    trap::necp_before_fork();
    pid_t racing = fork();
    trap::necp_after_fork();
    if (racing < 0) abort();
    if (racing == 0) {
      close(gate[0]);
      alarm(5);
      trap::necp_reset(trap::NecpReset::Fork);
      std::string file = test_root + "/../network-v4";
      if (unlink(file.c_str()) || mkfifo(file.c_str(), 0600) || write(gate[1], "p", 1) != 1) _exit(1);
      int writer = open(file.c_str(), O_WRONLY);
      if (writer < 0 || !publish_route(recover, ip, registered) ||
          !consume(alias, true) || !consume(alias, true) || readable(alias)) _exit(1);
      if (!recover) {
        if (!publish_route(true, ip, registered, 0, false) || readable(alias)) _exit(1);
        const uint32_t entry[] = {htonl(ip), htonl(0xffffff00), 0, htonl(registered)};
        if (write(writer, entry, sizeof entry) != sizeof entry) _exit(1);
      }
      _exit(0);
    }
    close(gate[1]);
    char ready;
    alarm(8);
    if (read(gate[0], &ready, 1) != 1) abort();
    close(gate[0]);
    trap::necp_route_tick();
    bool ok = waitpid(racing, &switched, 0) == racing && WIFEXITED(switched) && WEXITSTATUS(switched) == 0;
    alarm(0);
    trap::necp_route_event();
    return ok && !readable(first) && consume(second, true, &after) && details(first, 5, 0x1401, after);
  };
  check("NECP concurrent withdrawal reaches private descriptor without restoring shared PS", during_read(false));
  check("NECP stale panel read cannot revoke a concurrent live recovery", during_read(true));
  route_addr = htonl(ip);
  trap::necp_route_tick();
  check("NECP live source agrees after concurrent recovery", !readable(first) && !readable(second));
  // A stale panel source must not lend the live route its transport or gateway.
  route_addr = htonl(ip + 1);
  trap::necp_route_tick();
  check("NECP unmatched live source keeps route without stale metadata", consume(first, true) &&
        consume(first, true) && consume(second, true) && details(first, 0, 0x1400));
  // A brief route loss stays up within the 15-second grace period, recovers quietly,
  // and drops once the grace period expires.
  route_addr = 0;
  mock_time += 5 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP transient route loss stays up", !readable(first) && !readable(second));
  route_addr = htonl(ip + 1);
  mock_time += 2 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP transient route recovery stays quiet", !readable(first) && !readable(second));
  // No rename: the panel has stopped with an old network-v4 file in place.
  route_addr = 0;
  mock_time += 15 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP stale panel file", readable(first) && readable(second) && consume(second, false));
  trap::necp_before_fork();
  pid_t child = fork();
  trap::necp_after_fork();
  if (child == 0) {
    trap::necp_reset(trap::NecpReset::Fork);
    _exit(consume(alias, false) && consume(alias, false) && !readable(alias) ? 0 : 1);
  }
  int status = 0;
  check("NECP child drains inherited alias", child > 0 && waitpid(child, &status, 0) == child &&
        WIFEXITED(status) && WEXITSTATUS(status) == 0 && !readable(first) && !consume(first, false));
  check("NECP parent wakes after child read", publish_route(true) && readable(first) &&
        consume(first, true) && consume(first, true) && consume(second, true));
  trap::net_fd_closed(first);
  close(first);
  int replacement = eventfd(0, EFD_NONBLOCK);
  check("NECP closed number reused", alias >= 0 && replacement == first);
  mock_time += 15 * commpage::kFrequency;
  check("NECP disconnect reaches only live descriptors", publish_route(false) &&
        !readable(replacement) && readable(alias) && readable(second) && consume(alias, false));
  trap::net_fd_closed(alias);
  trap::net_fd_closed(second);
  close(alias);
  close(second);
  close(replacement);
  check("NECP last close removes watch", fcntl(route_source, F_GETFD) == -1 && errno == EBADF);
  unlink((std::string(dir) + "/network-v4").c_str());

  // NetworkLink withdraws a failed publication and writes an empty DNS policy.
  // A new client can drain its offline result before the next route rename.
  std::string dns = std::string(dir) + "/network-dns";
  int policy = open(dns.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
  check("NECP empty panel policy", policy >= 0 && close(policy) == 0);
  auto retry = call(B_necp_open, {});
  int waiting = int(retry.v0);
  check("NECP subscriber starts offline after withdrawal", !retry.err && add(waiting) &&
        consume(waiting, false) && !readable(waiting));
  // Even without a panel rename, a direct read still samples the live route.
  route_addr = htonl(ip);
  check("NECP pending snapshot keeps interface polling", details(waiting, 0, 0x1400) &&
        readable(waiting) && consume(waiting, true));
  route_addr = 0;
  mock_time += 15 * commpage::kFrequency;
  check("NECP pending snapshot keeps result polling", consume(waiting, false) && !readable(waiting));
  check("NECP restored snapshot wakes idle subscriber before timer tick",
        publish_route(true, ip, mobile) && readable(waiting));
  check("NECP restored snapshot delivers the default route", consume(waiting, true) &&
        details(waiting, 5, 0x1401) && !readable(waiting));
  trap::necp_route_tick();
  check("NECP timer does not redeliver the restored route", !readable(waiting));
  route_addr = 0;
  mock_time += 15 * commpage::kFrequency;
  check("NECP second withdrawal reaches the subscriber",
        unlink((std::string(dir) + "/network-v4").c_str()) == 0 && readable(route_source, 1000));
  trap::necp_route_event();
  check("NECP second withdrawal drains offline", readable(waiting) && consume(waiting, false));
  route_addr = htonl(ip);
  check("NECP read sees recovery ahead of a second publication", consume(waiting, true) &&
        details(waiting, 0, 0x1400) && !readable(waiting));
  trap::net_fd_closed(waiting);
  close(waiting);
  // Give the synthetic route probe a real socket cost. With three slots
  // epoll, the watch and the probe fit until a second descriptor opens.
  auto limited = [&](int slots) {
    pid_t child = fork();
    if (child == 0) {
      limited_probe = true;
      lazy_epoll = slots > 1;
      auto sub = call(B_necp_open, {});
      int fd = int(sub.v0), spare[3];
      rlimit limit{};
      if (sub.err || getrlimit(RLIMIT_NOFILE, &limit)) _exit(1);
      for (int i = 0; i < slots; ++i)
        if ((spare[i] = dup(fd)) < 0) _exit(2);
      limit.rlim_cur = spare[slots - 1] + 1;
      for (int i = 0; i < slots; ++i) close(spare[i]);
      if (setrlimit(RLIMIT_NOFILE, &limit) || !add(fd) || !consume(fd, true)) _exit(3);
      if (lazy_epoll && probe_epoll != spare[0]) _exit(4);
      if (slots < 3) _exit(route_source < 0 ? 0 : 5);
      if (route_source < 0 || call(B_necp_open, {}).err) _exit(6);
      route_addr = htonl(ip + 1);
      _exit(consume(fd, true) && fcntl(route_source, F_GETFD) < 0 && errno == EBADF ? 0 : 7);
    }
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  };
  check("NECP retry watch leaves the final socket slot for polling", limited(1));
  check("NECP lazy epoll takes priority over the retry watch", limited(2));
  check("NECP retry watch yields to a later probe under pressure", limited(3));
  unlink(dns.c_str());
  rmdir(test_root.c_str());
  rmdir(dir);
  test_root = "/";
}

// Connect to a port held but not listening. Each attempt leaves one real
// ECONNREFUSED for Darwin SO_ERROR, even if the caller asks for only a byte.
// Check Darwin's truncated SO_TYPE result and the byte after the output.
// Local and Internet timeouts share the fault-contained guest copy boundary.
static void timeout_faults() {
  struct DarwinTimeval { int64_t sec; int32_t usec, pad; };
  const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  uint8_t* guard = gmem + (1 << 19);
  const uint64_t address = reinterpret_cast<uint64_t>(guard);
  for (int domain : {AF_UNIX, AF_INET}) {
    for (int type : {SOCK_STREAM, SOCK_DGRAM}) {
      int fd = socket(domain, type, 0);
      check("timeout fault socket", fd >= 0);
      if (fd < 0) continue;
      for (int opt : {0x1005, 0x1006}) {
        auto set = [&](uint64_t value, uint32_t size = 16) {
          return call(B_setsockopt, {uint64_t(fd), 0xffff, uint64_t(opt), value, size});
        };
        auto get = [&](uint64_t value, uint64_t length) {
          return call(B_getsockopt, {uint64_t(fd), 0xffff, uint64_t(opt), value, length});
        };
        *P<DarwinTimeval>(kData) = {1, 500000, 0};
        check("timeout fault seed", !set(G(kData)).err);
        check("timeout guard PROT_NONE", mprotect(guard, page, PROT_NONE) == 0);
        puts("timeout PROT_NONE setter probe");
        check("timeout inaccessible setter returns EFAULT", set(address).err == darwin::EFAULT_);
        check("timeout short size precedes copy", set(address, 15).err == darwin::EINVAL_);
        *P<uint32_t>(kLen) = 16;
        check("timeout inaccessible output returns EFAULT", get(address, G(kLen)).err == darwin::EFAULT_);
        check("timeout inaccessible length returns EFAULT", get(G(kData), address).err == darwin::EFAULT_);
        *P<uint32_t>(kLen) = 0;
        check("timeout empty result skips inaccessible value", !get(address, G(kLen)).err && !*P<uint32_t>(kLen));
        check("timeout guard restore", mprotect(guard, page, PROT_READ | PROT_WRITE) == 0);
        *P<uint32_t>(kLen) = 16;
        auto result = get(G(kData), G(kLen));
        auto value = *P<DarwinTimeval>(kData);
        check("timeout failed setter preserves host value", !result.err && value.sec == 1 && value.usec == 500000);

        *reinterpret_cast<DarwinTimeval*>(guard) = {2, 250000, 0};
        *reinterpret_cast<uint32_t*>(guard + 32) = 16;
        check("timeout guard read-only", mprotect(guard, page, PROT_READ) == 0);
        check("timeout read-only input succeeds", !set(address).err);
        *P<uint32_t>(kLen) = 16;
        check("timeout read-only output returns EFAULT", get(address, G(kLen)).err == darwin::EFAULT_);
        check("timeout read-only length returns EFAULT", get(G(kData), address + 32).err == darwin::EFAULT_);
        check("timeout guard final restore", mprotect(guard, page, PROT_READ | PROT_WRITE) == 0);
        *P<uint32_t>(kLen) = 16;
        result = get(G(kData), G(kLen));
        value = *P<DarwinTimeval>(kData);
        check("timeout read-only input reaches host", !result.err && value.sec == 2 && value.usec == 250000);
      }
      close(fd);
    }
  }
}

// Local sockets must reach the same timeval/FIONREAD conversions as Internet sockets.
static void local_options() {
  struct DarwinTimeval { int64_t sec; int32_t usec, pad; };
  static_assert(sizeof(DarwinTimeval) == 16);
  for (int type : {SOCK_STREAM, SOCK_DGRAM}) {
    const char* kind = type == SOCK_STREAM ? "stream" : "datagram";
    auto report = [&](const char* what, bool ok) {
      std::string name = std::string("local ") + kind + " " + what;
      check(name.c_str(), ok);
    };
    int pair[2];
    if (socketpair(AF_UNIX, type, 0, pair)) { report("setup", false); continue; }
    int alias = dup(pair[0]);
    report("dup", alias >= 0);
    for (int opt : {0x1005, 0x1006}) {
      *P<DarwinTimeval>(kData) = {1, 500000, 0};
      auto set = call(B_setsockopt, {uint64_t(pair[0]), 0xffff, uint64_t(opt), G(kData), 16});
      memset(gmem + kData, 0xa5, 17);
      *P<uint32_t>(kLen) = 16;
      auto get = call(B_getsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), G(kData), G(kLen)});
      auto value = *P<DarwinTimeval>(kData);
      report(opt == 0x1005 ? "send timeout survives dup" : "receive timeout survives dup",
             !set.err && !get.err && *P<uint32_t>(kLen) == 16 && value.sec == 1 &&
             value.usec == 500000 && value.pad == 0 && gmem[kData + 16] == 0xa5);
      report("timeout set rejects short timeval",
             call(B_setsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), G(kData), 15}).err == darwin::EINVAL_);
      for (uint32_t len : {0u, 1u, 7u, 8u, 12u, 15u, 16u, 17u, 20u}) {
        const DarwinTimeval expected{1, 500000, 0};
        const uint32_t used = std::min<uint32_t>(len, sizeof expected);
        memset(gmem + kData, 0xa5, sizeof expected + 1);
        *P<uint32_t>(kLen) = len;
        auto prefix = call(B_getsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), G(kData), G(kLen)});
        report("timeout get prefix", !prefix.err && *P<uint32_t>(kLen) == used &&
               !memcmp(gmem + kData, &expected, used) && gmem[kData + used] == 0xa5);
      }
      for (uint32_t len : {17u, 20u}) {
        *P<DarwinTimeval>(kData) = {1, 500000, 0};
        report("timeout set ignores trailing bytes",
               !call(B_setsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), G(kData), len}).err);
      }
      report("timeout set rejects invalid guest pointer",
             call(B_setsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), 0, 16}).err == darwin::EFAULT_);
      *P<DarwinTimeval>(kData) = {0, 0, 0};
      set = call(B_setsockopt, {uint64_t(alias), 0xffff, uint64_t(opt), G(kData), 16});
      *P<uint32_t>(kLen) = 16;
      get = call(B_getsockopt, {uint64_t(pair[0]), 0xffff, uint64_t(opt), G(kData), G(kLen)});
      value = *P<DarwinTimeval>(kData);
      report("timeout reset", !set.err && !get.err && !value.sec && !value.usec && !value.pad);
    }
    auto nread = [&](int expected) {
      *P<int>(kData) = -1;
      *P<uint32_t>(kLen) = sizeof(int);
      auto r = call(B_getsockopt, {uint64_t(alias), 0xffff, 0x1020, G(kData), G(kLen)});
      return !r.err && *P<uint32_t>(kLen) == sizeof(int) && *P<int>(kData) == expected;
    };
    report("SO_NREAD empty", nread(0));
    report("send data", send(pair[1], "hello", 5, 0) == 5);
    report("SO_NREAD before read", nread(5));
    if (type == SOCK_STREAM) {
      report("partial read", recv(pair[0], gmem + kAddr, 2, 0) == 2);
      report("SO_NREAD after partial read", nread(3));
      report("drain", recv(pair[0], gmem + kAddr, 3, 0) == 3);
    } else {
      report("drain", recv(pair[0], gmem + kAddr, 5, 0) == 5);
    }
    report("SO_NREAD drained", nread(0));
    *P<int>(kData) = -1;
    *P<uint32_t>(kLen) = 4;
    auto unknown = call(B_getsockopt, {uint64_t(alias), 0xffff, 0x7fffffff, G(kData), G(kLen)});
    report("unknown advisory option retained", !unknown.err && *P<int>(kData) == 0);
    if (alias >= 0) close(alias);
    close(pair[0]);
    close(pair[1]);
  }
}

static bool socket_type(int fd, int expected) {
  for (uint32_t len = 0; len <= sizeof expected; ++len) {
    memset(gmem + kData, 0xa5, sizeof expected + 1);
    *P<uint32_t>(kLen) = len;
    auto r = call(B_getsockopt, {uint64_t(fd), 0xffff, 0x1008, G(kData), G(kLen)});
    if (r.err || *P<uint32_t>(kLen) != len || memcmp(gmem + kData, &expected, len) ||
        gmem[kData + len] != 0xa5) return false;
  }
  return true;
}

static bool received_route_type() {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return false;
  char byte = 0;
  iovec iov{&byte, 1};
  alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))]{};
  msghdr msg{};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  // Only the sender opens a Darwin route socket. No process-local hint
  // is available to the parent when it queries the received descriptor.
  pid_t sender = fork();
  if (!sender) {
    close(pair[0]);
    auto route = call(B_socket, {17, SOCK_RAW, 0});
    if (route.err) _exit(1);
    int fd = static_cast<int>(route.v0);
    auto* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof fd);
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    _exit(sendmsg(pair[1], &msg, 0) == 1 ? 0 : 2);
  }
  close(pair[1]);
  bool received = sender > 0 && readable(pair[0], 3000) && recvmsg(pair[0], &msg, 0) == 1;
  close(pair[0]);
  int status;
  if (sender < 0 || waitpid(sender, &status, 0) != sender || status || !received) return false;
  auto* c = CMSG_FIRSTHDR(&msg);
  if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
      c->cmsg_len != CMSG_LEN(sizeof(int))) return false;
  int fd;
  memcpy(&fd, CMSG_DATA(c), sizeof fd);
  bool ok = socket_type(fd, SOCK_RAW);
  close(fd);
  return ok;
}

static void local_buffers() {
  for (int type : {SOCK_STREAM, SOCK_DGRAM}) {
    const char* kind = type == SOCK_STREAM ? "stream" : "datagram";
    auto report = [&](const char* what, bool ok) {
      std::string name = std::string("local ") + kind + " buffer " + what;
      check(name.c_str(), ok);
    };
    int pair[2];
    if (socketpair(AF_UNIX, type, 0, pair)) { report("setup", false); continue; }
    int alias = dup(pair[0]);
    report("alias", alias >= 0);
    for (int host_opt : {SO_SNDBUF, SO_RCVBUF}) {
      const uint64_t opt = host_opt == SO_SNDBUF ? 0x1001 : 0x1002;
      for (int requested : {32768, 65536}) {
        report("native set", setsockopt(pair[0], SOL_SOCKET, host_opt, &requested, sizeof requested) == 0);
        int expected = 0;
        socklen_t size = sizeof expected;
        report("native get", getsockopt(pair[0], SOL_SOCKET, host_opt, &expected, &size) == 0 && expected > 0);
        for (uint32_t len = 0; len <= sizeof expected; ++len) {
          memset(gmem + kData, 0xa5, sizeof expected + 1);
          *P<uint32_t>(kLen) = len;
          auto r = call(B_getsockopt, {uint64_t(alias), 0xffff, opt, G(kData), G(kLen)});
          report("prefix", !r.err && *P<uint32_t>(kLen) == len &&
                 !memcmp(gmem + kData, &expected, len) && gmem[kData + len] == 0xa5);
        }
        *P<uint32_t>(kLen) = sizeof expected;
        report("null output", !call(B_getsockopt, {uint64_t(alias), 0xffff, opt, 0, G(kLen)}).err &&
               *P<uint32_t>(kLen) == 0);
        report("bad length pointer", call(B_getsockopt, {uint64_t(alias), 0xffff, opt, G(kData), 0}).err == darwin::EFAULT_);
        *P<uint32_t>(kLen) = sizeof expected;
        report("bad output pointer", call(B_getsockopt, {uint64_t(alias), 0xffff, opt, 1, G(kLen)}).err == darwin::EFAULT_);
      }
    }
    if (alias >= 0) close(alias);
    close(pair[0]);
    close(pair[1]);
  }
}

static void pending_error() {
  int server = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof addr;
  if (server < 0 || bind(server, reinterpret_cast<sockaddr*>(&addr), size) ||
      getsockname(server, reinterpret_cast<sockaddr*>(&addr), &size)) {
    check("SO_ERROR setup", false);
    if (server >= 0) close(server);
    return;
  }
  auto once = [&](uint64_t dst, uint32_t len, int error = 0) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    pollfd p{fd, POLLOUT, 0};
    darwin_in(kAddr, addr.sin_port, addr.sin_addr.s_addr);
    bool ready = call(B_connect, {uint64_t(fd), G(kAddr), 16}).err == darwin::EINPROGRESS_ &&
                 poll(&p, 1, 2000) == 1 && (p.revents & POLLERR);
    auto get = [&](uint64_t value, uint64_t length) {
      return call(B_getsockopt, {static_cast<uint64_t>(fd), 0xffff, 0x1007, value, length}).err;
    };
    // A failed length read precedes consumption. A failed value write follows it.
    bool ok = ready && get(G(kData), 0) == darwin::EFAULT_;
    *P<uint32_t>(kLen) = len;
    *P<int>(kData) = -1;
    ok = ok && get(dst, G(kLen)) == error;
    int expected = -1, refused = darwin::ECONNREFUSED_;
    uint32_t used = dst ? std::min<uint32_t>(len, sizeof refused) : 0;
    if (!error) memcpy(&expected, &refused, used);
    ok = ok && *P<uint32_t>(kLen) == (error ? len : used) && *P<int>(kData) == expected;
    *P<uint32_t>(kLen) = sizeof(int);
    ok = ok && !get(G(kData), G(kLen)) && !*P<int>(kData);
    close(fd);
    return ok;
  };
  std::string original = g_exe_path;
  g_log_mask = static_cast<uint32_t>(Log::kStoreNet);
  check("Store ignores other programs", once(G(kData), 4) && store_rows.empty());
  strcpy(g_exe_path, "/Applications/Music.app/Music");
  g_log_mask = 0;
  check("Music observation is opt-in", once(G(kData), 4) && store_rows.empty());
  g_log_mask = static_cast<uint32_t>(Log::kStoreNet);
  check("SO_ERROR zero length consumes", once(G(kData), 0));
  check("SO_ERROR short translated prefix", once(G(kData), 1) && once(G(kData), 2) && once(G(kData), 3));
  auto rows = [](int attempt, int code) {
    return "store-net 2 2 36 " + std::to_string(attempt) + "\nstore-net 2 3 " +
           std::to_string(code) + " " + std::to_string(2 * attempt - 1) + "\nstore-net 2 3 0 " +
           std::to_string(2 * attempt) + "\n";
  };
  check("Music ignores incomplete errors", store_rows == rows(1, -2) + rows(2, -2) + rows(3, -2) + rows(4, -2));
  store_rows.clear();
  check("SO_ERROR full and oversized", once(G(kData), 4) && once(G(kData), 8));
  check("Music sees each delivered refusal once", store_rows == rows(5, 61) + rows(6, 61));
  store_rows.clear();
  check("SO_ERROR null value consumes", once(0, 4));
  check("SO_ERROR copyout fault consumes", once(1, 8, darwin::EFAULT_));
  check("Music ignores undelivered errors", store_rows == rows(7, -2) + rows(8, -2));
  store_rows.clear();
  auto read_option = [&] {
    *P<uint32_t>(kLen) = sizeof(int);
    return !call(B_getsockopt, {uint64_t(server), 0xffff, 0x1007, G(kData), G(kLen)}).err;
  };
  std::string expected;
  for (int i = 17; i <= 128; ++i) expected += "store-net 2 3 0 " + std::to_string(i) + "\n";
  expected += "store-net 2 3 -3 129\nstore-net 2 2 36 9\n";
  bool ok = true;
  for (int i = 17; i <= 130; ++i) ok = read_option() && ok;
  check("Music caps stages independently", ok && once(G(kData), 4) && store_rows == expected);
  store_rows.clear();
  for (auto how : {trap::NecpReset::Fork, trap::NecpReset::Spawn}) {
    pid_t child = fork();
    if (!child) {
      trap::necp_reset(how);
      _exit(read_option() && store_rows == "store-net 2 3 0 1\n" ? 0 : 1);
    }
    int status = 0;
    check("Store child starts with fresh budget", child > 0 && waitpid(child, &status, 0) == child && status == 0);
  }
  check("Store parent budget stays exhausted", read_option() && store_rows.empty());
  g_log_mask = 0;
  strcpy(g_exe_path, original.c_str());
  store_rows.clear();
  close(server);
}

// Keep membership local to loopback. No packets are sent.
static void multicast_options() {
  auto sock = call(B_socket, {2, SOCK_DGRAM, 0});
  check("multicast socket", !sock.err);
  if (sock.err) return;
  const uint64_t fd = sock.v0;
  auto set = [&](uint64_t opt, uint64_t size) {
    return !call(B_setsockopt, {fd, 0, opt, G(kData), size}).err;
  };
  auto get = [&](uint64_t opt, uint32_t size) {
    *P<uint32_t>(kLen) = size;
    memset(gmem + kData, 0, size);
    return !call(B_getsockopt, {fd, 0, opt, G(kData), G(kLen)}).err && *P<uint32_t>(kLen) == size;
  };
  *P<uint32_t>(kData) = htonl(INADDR_LOOPBACK);
  check("multicast interface", set(9, 4) && get(9, 4) && *P<uint32_t>(kData) == htonl(INADDR_LOOPBACK));
  gmem[kData] = 7;
  check("multicast TTL", set(10, 1) && get(10, 1) && gmem[kData] == 7);
  gmem[kData] = 1;
  check("multicast loop", set(11, 1) && get(11, 1) && gmem[kData] == 1);
  *P<uint32_t>(kData) = htonl(0xe00000fb);
  *P<uint32_t>(kData + 4) = htonl(INADDR_LOOPBACK);
  check("multicast rejects bad sizes", !set(9, 12) && !set(10, 2) && !set(12, 4) && !set(12, 12));
  check("mDNS join and leave", set(12, 8) && set(13, 8));
  check("membership is write-only", !get(12, 8) && !get(13, 8));
  close(static_cast<int>(fd));
}

// A wildcard mDNS receiver needs the datagram's destination and incoming
// interface separately from its peer. Exercise recvmsg on loopback only.
static void ipv4_metadata() {
  auto sock = call(B_socket, {2, SOCK_DGRAM, 0});
  check("IPv4 metadata socket", !sock.err);
  if (sock.err) return;
  const uint64_t fd = sock.v0;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof addr;
  if (bind(fd, reinterpret_cast<sockaddr*>(&addr), size) ||
      getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &size)) {
    check("IPv4 metadata bind", false);
    close(fd);
    return;
  }
  auto enable = [&](uint64_t opt, int on) {
    *P<int>(kData) = on;
    if (call(B_setsockopt, {fd, 0, opt, G(kData), 4}).err) return false;
    *P<uint32_t>(kLen) = 4;
    *P<int>(kData) = -1;
    return !call(B_getsockopt, {fd, 0, opt, G(kData), G(kLen)}).err &&
           *P<uint32_t>(kLen) == 4 && *P<int>(kData) == on;
  };
  auto receive = [&](bool dst, bool iface, uint32_t room = 48, bool tos = false) {
    struct Header {  // Darwin arm64 msghdr
      uint64_t name;
      uint32_t name_len;
      iovec* iov;
      int32_t count;
      uint64_t control;
      uint32_t control_len, flags;
    };
    auto& msg = *P<Header>(kAddr);
    *P<iovec>(kPeer) = {gmem + kLen, 1};
    msg = {0, 0, P<iovec>(kPeer), 1, G(kData), room, 0};
    memset(gmem + kData, 0xa5, 65);
    if (sendto(fd, "x", 1, 0, reinterpret_cast<sockaddr*>(&addr), size) != 1) return false;
    auto result = call(B_recvmsg, {fd, G(kAddr), 0x80});  // MSG_DONTWAIT
    if (result.err || result.v0 != 1 || gmem[kLen] != 'x' || gmem[kData + room] != 0xa5) return false;
    // Check the exact guest order, including a short final record. A small
    // TOS record must not displace the larger interface record.
    const uint32_t dest[] = {16, IPPROTO_IP, 7, addr.sin_addr.s_addr};
    const uint32_t header[] = {32, IPPROTO_IP, 20};
    const uint8_t link[20] = {20, 18, 1, 0, 0x18, 3, 0, 0, 'l', 'o', '0'};
    const uint32_t mark[] = {13, IPPROTO_IP, 27, 0x2a};
    uint8_t expected[64];
    uint32_t n = 0;
    auto add = [&](const auto& part) {
      memcpy(expected + n, part, sizeof part);
      n += sizeof part;
    };
    if (dst) add(dest);
    if (iface) { add(header); add(link); }
    if (tos) add(mark);
    return msg.flags == (n > room ? 0x20u : 0u) && msg.control_len == std::min(n, room) &&
           !memcmp(gmem + kData, expected, msg.control_len);
  };
  check("IPv4 metadata opt-in", receive(false, false));
  check("IP_RECVIF", enable(20, 1) && receive(false, true, 32));
  bool dst = enable(7, 1);
  check("IP_RECVDSTADDR and IP_RECVIF", dst && receive(true, true));
  check("IPv4 destination still fits", receive(true, true, 16));
  check("IPv4 metadata truncated", receive(dst, true, 15) && receive(dst, true, 0));
  check("IPv4 metadata order with TOS", enable(27, 1) && enable(3, 0x2a) && receive(dst, true, 64, true));
  check("IPv4 short prefix with TOS", receive(dst, true, 7, true) && receive(dst, true, 16, true) &&
        receive(dst, true, 31, true) && receive(dst, true, 45, true));
  check("IPv4 TOS off", enable(27, 0) && receive(dst, true));
  check("IP_RECVDSTADDR alone", enable(20, 0) && receive(true, false, 16));
  check("IPv4 metadata off", enable(7, 0) && receive(false, false));
  check("IPv4 metadata requires int", call(B_setsockopt, {fd, 0, 7, G(kData), 1}).err == darwin::EINVAL_ &&
                                      call(B_setsockopt, {fd, 0, 20, G(kData), 8}).err == darwin::EINVAL_);
  close(fd);
}

// Exercise the real sysctl handler against a local byte stream only.
static int resolver_fd = -1;
static int resolver_client = -1;
enum ResolverFault {
  kSendInterrupted = 1, kSendShort = 2, kRecvInterrupted = 4, kRecvShort = 8,
  kSendZero = 16, kSendFailed = 32, kRecvFailed = 64, kRecvTimeout = 128,
  kGuestSignal = 256, kRecvDeadline = 512, kAnswerPhase = 1024, kFieldDelay = 2048,
  kRecvCompleteSignal = 4096,
};
static unsigned resolver_faults;
static unsigned resolver_injected;
static size_t resolver_received, resolver_fault_after;
static unsigned resolver_reads_with_signal;
static void resolver_inject(unsigned fault) {
  resolver_injected |= fault;
  resolver_faults &= ~fault;
  if (resolver_faults & kGuestSignal) {
    resolver_injected |= kGuestSignal;
    resolver_signal_pending = true;
  }
}
extern "C" int __real_connect(int, const sockaddr*, socklen_t);
extern "C" int __wrap_connect(int fd, const sockaddr* addr, socklen_t len) {
  if (resolver_fd < 0) return __real_connect(fd, addr, len);
  if (len != sizeof(sockaddr_un) || addr->sa_family != AF_UNIX ||
      strcmp(reinterpret_cast<const sockaddr_un*>(addr)->sun_path, "/dev/socket/dnsproxyd")) abort();
  resolver_client = fd;
  return dup2(resolver_fd, fd) < 0 ? -1 : 0;
}

// Only the resolver's private stream is faulted; the actual bytes still use
// socketpair. A short status is permitted even with MSG_WAITALL (recv(2)).
extern "C" ssize_t __real_send(int, const void*, size_t, int);
extern "C" ssize_t __wrap_send(int fd, const void* data, size_t size, int flags) {
  if (fd == resolver_client) {
    if (resolver_faults & kSendInterrupted) {
      resolver_inject(kSendInterrupted);
      errno = EINTR;
      return -1;
    }
    if (resolver_faults & kSendZero) { resolver_injected |= kSendZero; return 0; }
    if (resolver_faults & kSendFailed) { resolver_injected |= kSendFailed; errno = EPIPE; return -1; }
    if (resolver_faults & kSendShort) {
      resolver_inject(kSendShort);
      size = std::min<size_t>(size, 2);
    }
  }
  return __real_send(fd, data, size, flags);
}

extern "C" ssize_t __real_recv(int, void*, size_t, int);
extern "C" ssize_t __wrap_recv(int fd, void* data, size_t size, int flags) {
  // The resolver is the only receive path while resolve4 is active. Keep the
  // injected fault independent of the host descriptor number: dup2 may give
  // the test socket a different number on another runner.
  if (fd == resolver_client && resolver_signal_pending) ++resolver_reads_with_signal;
  const bool phase = !(resolver_faults & kAnswerPhase) || resolver_received >= resolver_fault_after;
  if (phase && (resolver_faults & kAnswerPhase)) resolver_injected |= kAnswerPhase;
  bool delayed = false;
  if (phase && (resolver_faults & kRecvCompleteSignal)) resolver_inject(kRecvCompleteSignal);
  if (phase && (resolver_faults & (kRecvInterrupted | kRecvShort | kRecvFailed | kRecvTimeout))) {
    if (resolver_faults & kRecvInterrupted) {
      resolver_inject(kRecvInterrupted);
      errno = EINTR;
      return -1;
    }
    if (resolver_faults & kRecvFailed) { resolver_injected |= kRecvFailed; errno = EIO; return -1; }
    if (resolver_faults & kRecvTimeout) { resolver_injected |= kRecvTimeout; errno = EAGAIN; return -1; }
    if (resolver_faults & kRecvShort) {
      resolver_inject(kRecvShort);
      size = std::min<size_t>(size, 2);
      if (resolver_faults & kRecvDeadline) {
        resolver_injected |= kRecvDeadline;
        delayed = true;
      }
    }
  }
  ssize_t received = __real_recv(fd, data, size, flags);
  if (fd == resolver_client && received > 0) resolver_received += static_cast<size_t>(received);
  if (delayed) usleep(30000);
  if (phase && (resolver_faults & kFieldDelay) && received > 0) {
    resolver_injected |= kFieldDelay;
    usleep(8000);
  }
  return received;
}

extern "C" ssize_t __wrap___recv_chk(int fd, void* data, size_t size, size_t object_size,
                                      int flags) {
  if (size > object_size) abort();
  return __wrap_recv(fd, data, size, flags);
}

static void dns_answers() {
  const std::string ok("222", 4), end(4, '\0');
  auto record = [](uint32_t ip, const std::string& canon, bool v6 = false) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(ip);
    sockaddr_in6 addr6{};
    addr6.sin6_family = AF_INET6;
    uint32_t header[] = {htonl(1), 0, htonl(v6 ? AF_INET6 : AF_INET), htonl(SOCK_STREAM),
                         htonl(IPPROTO_TCP), htonl(v6 ? sizeof addr6 : sizeof addr)};
    std::string row(reinterpret_cast<char*>(header), sizeof header);
    if (v6) row.append(reinterpret_cast<char*>(&addr6), sizeof addr6);
    else row.append(reinterpret_cast<char*>(&addr), sizeof addr);
    uint32_t n = htonl(canon.size());
    return row.append(reinterpret_cast<char*>(&n), sizeof n) + canon;
  };
  auto query = [](const std::string& wire, size_t cap, std::initializer_list<uint32_t> expected,
                  unsigned faults = 0, bool sent = true, size_t fault_after = 4) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) ||
        write(pair[1], wire.data(), wire.size()) != static_cast<ssize_t>(wire.size()) ||
        shutdown(pair[1], SHUT_WR)) abort();
    resolver_fd = pair[0];
    resolver_faults = faults;
    resolver_injected = 0;
    resolver_signal_pending = false;
    resolver_received = 0;
    resolver_fault_after = fault_after;
    resolver_reads_with_signal = 0;
    constexpr char name[] = "example.invalid";
    memcpy(P<char>(kAddr), name, sizeof name);
    *P<size_t>(kLen) = cap;
    memset(P<char>(kData), 0xa5, 16);
    uint64_t args[] = {0, 0, G(kData), G(kLen), G(kAddr), sizeof name - 1};
    auto result = trap::resolve4(args);
    unsigned injected = resolver_injected;
    bool signal_pending = resolver_signal_pending;
    resolver_signal_pending = false;
    resolver_faults = 0;
    resolver_client = -1;
    resolver_fd = -1;
    constexpr char request[] = "getaddrinfo example.invalid ^ 0 2 1 6 0";
    char received[sizeof request + 1];
    ssize_t got = recv(pair[1], received, sizeof received, MSG_DONTWAIT);
    bool partial_sent = (faults & (kSendShort | kGuestSignal)) == (kSendShort | kGuestSignal);
    bool sent_ok = partial_sent ? got == 2 && !memcmp(request, received, 2)
                  : sent ? got == sizeof request && !memcmp(request, received, sizeof request)
                         : got < 0 && errno == EAGAIN;
    close(pair[0]);
    close(pair[1]);
    if (injected != faults || signal_pending != bool(faults & kGuestSignal) || resolver_reads_with_signal ||
        !sent_ok || result.err || *P<size_t>(kLen) != expected.size() * 4) {
      printf("resolver fixture: faults=%u injected=%u got=%zd sent=%d err=%d bytes=%zu expected=%zu\n",
             faults, injected, got, sent_ok, result.err, *P<size_t>(kLen), expected.size() * 4);
      return false;
    }
    size_t pos = kData;
    for (uint32_t ip : expected) {
      if (*P<uint32_t>(pos) != htonl(ip)) return false;
      pos += 4;
    }
    return *P<uint8_t>(pos) == 0xa5;
  };
  const uint32_t a = 0xc0000201, b = 0xc0000202;
  const auto alias = record(a, std::string("cdn.invalid", 12)), plain = record(b, "");
  check("dnsproxyd plain IPv4", query(ok + plain + end, 8, {b}));
  check("dnsproxyd canonical name then IPv4", query(ok + alias + plain + end, 8, {a, b}));
  check("dnsproxyd skips IPv6 and its name", query(ok + record(0, "test", true) + plain + end, 8, {b}));
  check("dnsproxyd respects short capacity", query(ok + alias + plain + end, 7, {a}));
  check("dnsproxyd drops a truncated name", query(ok + alias.substr(0, alias.size() - 1), 8, {}));
  check("dnsproxyd preserves a negative answer", query(std::string("401", 4), 8, {}));
  check("dnsproxyd retries an interrupted request", query(ok + plain + end, 8, {b}, kSendInterrupted));
  check("dnsproxyd completes a short request", query(ok + plain + end, 8, {b}, kSendShort));
  check("dnsproxyd retries an interrupted status", query(ok + plain + end, 8, {b}, kRecvInterrupted));
  check("dnsproxyd completes a short status", query(ok + plain + end, 8, {b}, kRecvShort));
  check("dnsproxyd completes interrupted short I/O", query(ok + alias + plain + end, 8, {a, b},
        kSendInterrupted | kSendShort | kRecvInterrupted | kRecvShort));
  check("dnsproxyd fragmented negative stays negative", query(std::string("401", 4), 8, {}, kRecvShort));
  check("dnsproxyd truncated status stays empty", query("22", 8, {}));
  check("dnsproxyd malformed status stays empty", query("222x" + plain + end, 8, {}));
  check("dnsproxyd stops on zero send", query(ok + plain + end, 8, {}, kSendZero, false));
  check("dnsproxyd stops on send failure", query(ok + plain + end, 8, {}, kSendFailed, false));
  check("dnsproxyd stops on receive failure", query(ok + plain + end, 8, {}, kRecvFailed));
  check("dnsproxyd stops on receive timeout", query(ok + plain + end, 8, {}, kRecvTimeout));
  check("dnsproxyd yields an interrupted request to a guest signal",
        query(ok + plain + end, 8, {}, kSendInterrupted | kGuestSignal, false));
  check("dnsproxyd yields an interrupted status to a guest signal",
        query(ok + plain + end, 8, {}, kRecvInterrupted | kGuestSignal));
  check("dnsproxyd yields a short request to a guest signal",
        query(ok + plain + end, 8, {}, kSendShort | kGuestSignal));
  check("dnsproxyd yields a short status to a guest signal",
        query(ok + plain + end, 8, {}, kRecvShort | kGuestSignal));
  check("dnsproxyd retries an interrupted answer", query(ok + plain + end, 8, {b}, kAnswerPhase | kRecvInterrupted));
  check("dnsproxyd completes a short answer", query(ok + plain + end, 8, {b}, kAnswerPhase | kRecvShort));
  check("dnsproxyd yields an interrupted answer to a guest signal",
        query(ok + plain + end, 8, {}, kAnswerPhase | kRecvInterrupted | kGuestSignal));
  check("dnsproxyd yields a short answer to a guest signal",
        query(ok + plain + end, 8, {}, kAnswerPhase | kRecvShort | kGuestSignal));
  check("dnsproxyd retains a complete nameless answer before a guest signal",
        query(ok + plain + end, 8, {b}, kAnswerPhase | kRecvCompleteSignal | kGuestSignal,
              true, ok.size() + plain.size() - 4));
  check("dnsproxyd retains only complete answers before a guest signal",
        query(ok + alias + plain + end, 8, {a}, kAnswerPhase | kRecvInterrupted | kGuestSignal,
              true, ok.size() + alias.size()));
#if defined(IDROID_RESOLVER_TIMEOUT_MS) && IDROID_RESOLVER_TIMEOUT_MS == 20
  check("dnsproxyd keeps one deadline across a short answer",
        query(ok + plain + end, 8, {}, kAnswerPhase | kRecvShort | kRecvDeadline));
  check("dnsproxyd keeps one deadline across answer fields",
        query(ok + plain + end, 8, {}, kAnswerPhase | kFieldDelay));
  check("dnsproxyd keeps one deadline across a short status",
        query(ok + plain + end, 8, {}, kRecvShort | kRecvDeadline));
#endif
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (!guest_map()) return 1;
  if (getenv("SOCKTEST_TIMEOUT_FAULTS")) {
    timeout_faults();
    return failures ? 1 : 0;
  }
  if (!getenv("SOCKTEST_SKIP_TIMEOUT_FAULTS")) timeout_faults();
  dns_answers();
  local_options();
  check("SCM_RIGHTS route SO_TYPE prefixes", received_route_type());
  local_buffers();
  for (int type : {SOCK_STREAM, SOCK_DGRAM}) {
    int pair[2];
    if (socketpair(AF_UNIX, type, 0, pair)) return 1;
    check(type == SOCK_STREAM ? "stream SO_TYPE prefixes" : "datagram SO_TYPE prefixes",
          socket_type(pair[0], type));
    close(pair[0]);
    close(pair[1]);
  }
  spawn_net_fds();
  loopback_handoff();
  loopback_handoff(true);
  check("numeric IPv6 DNS scope", trap::dns_scope_id("7") == 7 && trap::dns_scope_id("012") == 12);
  unsigned lo = if_nametoindex("lo");
  check("named IPv6 DNS scope", lo && trap::dns_scope_id("lo") == lo);
  check("invalid IPv6 DNS scope", !trap::dns_scope_id("") && !trap::dns_scope_id("0") &&
        !trap::dns_scope_id("2147483648") && !trap::dns_scope_id("4294967297"));
  necp_monitor();
  pending_error();
  multicast_options();
  ipv4_metadata();

  // A listener on the loopback and one connection to it.
  trap::Sys r = call(B_socket, {2, SOCK_STREAM, 0});
  int listener = static_cast<int>(r.v0);
  check("socket(AF_INET, SOCK_STREAM)", r.err == 0 && listener >= 0);
  darwin_in(kAddr, 0, htonl(INADDR_LOOPBACK));
  r = call(B_bind, {static_cast<uint64_t>(listener), G(kAddr), 16});
  check("bind(127.0.0.1:0)", r.err == 0);
  *P<uint32_t>(kLen) = 16;
  r = call(B_getsockname, {static_cast<uint64_t>(listener), G(kAddr), G(kLen)});
  uint16_t port = 0;
  memcpy(&port, gmem + kAddr + 2, sizeof port);
  check("getsockname", r.err == 0 && port != 0);
  r = call(B_listen, {static_cast<uint64_t>(listener), 8});
  check("listen", r.err == 0);

  int client = static_cast<int>(call(B_socket, {2, SOCK_STREAM, 0}).v0);
  darwin_in(kAddr, port, htonl(INADDR_LOOPBACK));
  r = call(B_connect, {static_cast<uint64_t>(client), G(kAddr), 16});
  check("connect to the listener", r.err == 0);
  *P<uint32_t>(kLen) = 16;
  r = call(B_accept, {static_cast<uint64_t>(listener), G(kPeer), G(kLen)});
  int server = static_cast<int>(r.v0);
  check("accept", r.err == 0 && server >= 0);

  // The urgent byte arrives first, then a normal one. A recv that asks for the urgent
  // byte must get it, not the normal byte that follows it in the stream.
  const char urgent = 'A', normal = 'B';
  check("send an urgent byte", send(client, &urgent, 1, MSG_OOB) == 1);
  check("send a normal byte", send(client, &normal, 1, 0) == 1);
  memset(gmem + kData, 0, 16);
  r = call(B_recvfrom, {static_cast<uint64_t>(server), G(kData), 4, 0x1 /* Darwin MSG_OOB */, 0, 0});
  check("recv(MSG_OOB) returns the urgent byte",
        r.err == 0 && r.v0 == 1 && *P<char>(kData) == urgent);

  close(server);
  close(client);
  close(listener);

  // Verify Darwin socket options and batched sendmsg_x / recvmsg_x datagrams.
  {
    int u = static_cast<int>(call(B_socket, {2, SOCK_DGRAM, 0}).v0);
    darwin_in(kAddr, 0, htonl(INADDR_LOOPBACK));
    r = call(B_bind, {static_cast<uint64_t>(u), G(kAddr), 16});
    *P<uint32_t>(kLen) = 16;
    call(B_getsockname, {static_cast<uint64_t>(u), G(kAddr), G(kLen)});
    check("UDP socket for batch/sockopt", u >= 0 && r.err == 0);

    // Mapped IP_TTL, advisory IP_BOUND_IF, and unknown option rejection.
    int ttl = 42, got = 0;
    *P<int>(kData) = ttl;
    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 4 /*IP_TTL*/, G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    auto r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 4 /*IP_TTL*/, G(kData + 16), G(kLen)});
    got = *P<int>(kData + 16);
    check("IP_TTL round trip", r.err == 0 && r2.err == 0 && got == ttl);

    *P<int>(kData) = 4;
    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 25 /*IP_BOUND_IF*/, G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 25 /*IP_BOUND_IF*/, G(kData + 16), G(kLen)});
    check("advisory IP_BOUND_IF", r.err == 0 && r2.err == 0 && *P<int>(kData + 16) == 0);

    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 0x7f, G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 0x7f, G(kData + 16), G(kLen)});
    check("unknown sockopt refused", r.err == darwin::ENOPROTOOPT_ && r2.err == darwin::ENOPROTOOPT_);

    // sendmsg_x sends 2 datagrams; recvmsg_x with 3 slots receives 2 without blocking on the 3rd.
    struct MsghdrX {
      uint64_t name;
      uint32_t name_len, pad0;
      uint64_t iov;
      int32_t count, pad1;
      uint64_t control;
      uint32_t control_len, flags;
      uint64_t datalen;
    };
    static_assert(sizeof(MsghdrX) == 56);
    memcpy(gmem + 4096, "hello", 5);
    memcpy(gmem + 4112, "world!", 6);
    auto* siov = P<iovec>(4200);
    siov[0] = {gmem + 4096, 5};
    siov[1] = {gmem + 4112, 6};
    auto* smsg = P<MsghdrX>(4400);
    memset(smsg, 0, 2 * sizeof(MsghdrX));
    for (int i = 0; i < 2; ++i) {
      smsg[i].name = G(kAddr);
      smsg[i].name_len = 16;
      smsg[i].iov = G(4200 + i * sizeof(iovec));
      smsg[i].count = 1;
    }
    r = call(B_sendmsg_x, {static_cast<uint64_t>(u), G(4400), 2, 0});
    check("sendmsg_x batch of 2", r.err == 0 && r.v0 == 2 && smsg[0].datalen == 5 && smsg[1].datalen == 6);

    memset(gmem + 4608, 0, 64);
    auto* riov = P<iovec>(4736);
    for (int i = 0; i < 3; ++i) riov[i] = {gmem + 4608 + i * 16, 16};
    auto* rmsg = P<MsghdrX>(4864);
    memset(rmsg, 0, 3 * sizeof(MsghdrX));
    for (int i = 0; i < 3; ++i) {
      rmsg[i].iov = G(4736 + i * sizeof(iovec));
      rmsg[i].count = 1;
    }
    r = call(B_recvmsg_x, {static_cast<uint64_t>(u), G(4864), 3, 0});
    check("recvmsg_x partial batch of 2/3",
          r.err == 0 && r.v0 == 2 && rmsg[0].datalen == 5 && rmsg[1].datalen == 6 &&
          memcmp(gmem + 4608, "hello", 5) == 0 && memcmp(gmem + 4624, "world!", 6) == 0);

    // A per-packet TOS (including ECN) must not reject the first UDP send or
    // carry over to the second packet. Darwin sends an int but receives one byte.
    uint64_t udp = static_cast<uint64_t>(u);
    constexpr int recv_tos = 27, tos = 3;
    *P<int>(kData) = 1;
    check("IP_RECVTOS enabled", !call(B_setsockopt, {udp, IPPROTO_IP, recv_tos, G(kData), 4}).err);
    const uint32_t mark[] = {16, IPPROTO_IP, tos, 0x12a};
    memcpy(gmem + 5104, mark, sizeof mark);
    smsg[0].control = G(5104);
    smsg[0].control_len = sizeof mark;
    r = call(B_sendmsg_x, {udp, G(4400), 2, 0});
    check("IP_TOS per-packet batch sent", !r.err && r.v0 == 2);
    memset(gmem + 4608, 0, 32);
    memset(gmem + 5120, 0xa5, 33);
    for (int i = 0; i < 2; ++i) {
      rmsg[i].control = G(5120 + i * 16);
      rmsg[i].control_len = 16;
    }
    r = call(B_recvmsg_x, {udp, G(4864), 2, 0x80});  // MSG_DONTWAIT even if send failed
    const uint32_t expected[] = {13, IPPROTO_IP, recv_tos, 0x2a, 13, IPPROTO_IP, recv_tos, 0};
    check("IP_RECVTOS both packets delivered", !r.err && r.v0 == 2 &&
          !memcmp(gmem + 4608, "hello", 5) && !memcmp(gmem + 4624, "world!", 6) &&
          !rmsg[0].flags && !rmsg[1].flags && rmsg[0].control_len == 16 && rmsg[1].control_len == 16 &&
          !memcmp(gmem + 5120, expected, sizeof expected) && gmem[5152] == 0xa5);
    memset(gmem + 5120, 0xa5, 16);
    rmsg[0].control_len = 13;
    check("IP_RECVTOS short padding", !call(B_sendmsg, {udp, G(4400), 0}).err &&
          !call(B_recvmsg, {udp, G(4864), 0x80}).err && rmsg[0].flags == 0x20 &&
          rmsg[0].control_len == 13 && !memcmp(gmem + 5120, expected, 13) && gmem[5133] == 0xa5);
    *P<uint32_t>(5104) = 15;
    check("IP_TOS short int rejected", call(B_sendmsg, {udp, G(4400), 0}).err == darwin::EINVAL_ &&
          !readable(u));
    close(u);
  }

  // Verify ntstat control socket subscription, REM_SRC suppression, and Exec peer cleanup.
  {
    r = call(B_socket, {32 /*PF_SYSTEM*/, SOCK_DGRAM, 2 /*SYSPROTO_CONTROL*/});
    int ctl = static_cast<int>(r.v0);
    check("socket(PF_SYSTEM, SYSPROTO_CONTROL)", r.err == 0 && ctl >= 0);
    // sockaddr_ctl: len=32, family=32, ss_sysaddr=2, sc_id=2 (com.apple.network.statistics)
    uint8_t sctl[32] = {};
    sctl[0] = 32;
    sctl[1] = 32;
    uint16_t sysaddr = 2;
    uint32_t sc_id = 2;
    memcpy(sctl + 2, &sysaddr, 2);
    memcpy(sctl + 4, &sc_id, 4);
    memcpy(gmem + kAddr, sctl, sizeof sctl);
    r = call(B_connect, {static_cast<uint64_t>(ctl), G(kAddr), sizeof sctl});
    check("connect(ntstat)", r.err == 0);

    // ADD_ALL_SRCS for TCP (provider 2), context=1
    uint8_t add_req[40] = {};
    uint64_t ctx = 1;
    uint32_t mtype = 1002;
    uint16_t mlen = 40;
    uint32_t prov = 2;
    memcpy(add_req + 0, &ctx, 8);
    memcpy(add_req + 8, &mtype, 4);
    memcpy(add_req + 12, &mlen, 2);
    memcpy(add_req + 32, &prov, 4);
    memcpy(gmem + kData, add_req, sizeof add_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof add_req, 0, 0, 0});
    check("ntstat ADD_ALL_SRCS", r.err == 0 && r.v0 == sizeof add_req);

    uint8_t pkt[1024] = {};
    ssize_t n1 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t1 = 0;
    uint64_t srcref = 0;
    if (n1 >= 32) {
      memcpy(&t1, pkt + 8, 4);
      memcpy(&srcref, pkt + 16, 8);
    }
    check("ntstat emits SRC_ADDED for pid 42", n1 == 32 && t1 == 10001 && srcref == ((2ull << 32) | 42u));
    ssize_t n2 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t2 = 0;
    if (n2 >= 16) memcpy(&t2, pkt + 8, 4);
    check("ntstat emits SUCCESS after ADD_ALL_SRCS", n2 == 16 && t2 == 0);

    // REM_SRC must keep the source suppressed on subsequent GET_UPDATE(ALL).
    uint8_t rem_req[24] = {};
    ctx = 2;
    mtype = 1003;
    mlen = 24;
    memcpy(rem_req + 0, &ctx, 8);
    memcpy(rem_req + 8, &mtype, 4);
    memcpy(rem_req + 12, &mlen, 2);
    memcpy(rem_req + 16, &srcref, 8);
    memcpy(gmem + kData, rem_req, sizeof rem_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof rem_req, 0, 0, 0});
    check("ntstat REM_SRC", r.err == 0);
    // Drain SRC_REMOVED + SUCCESS.
    recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);

    uint8_t upd_req[24] = {};
    ctx = 3;
    mtype = 1007;  // GET_UPDATE
    mlen = 24;
    uint64_t all_ref = ~0ull;
    memcpy(upd_req + 0, &ctx, 8);
    memcpy(upd_req + 8, &mtype, 4);
    memcpy(upd_req + 12, &mlen, 2);
    memcpy(upd_req + 16, &all_ref, 8);
    memcpy(gmem + kData, upd_req, sizeof upd_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof upd_req, 0, 0, 0});
    check("ntstat GET_UPDATE after REM_SRC", r.err == 0);
    ssize_t n3 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t3 = 0;
    if (n3 >= 16) memcpy(&t3, pkt + 8, 4);
    check("REM_SRC suppresses re-announcement on GET_UPDATE", n3 == 16 && t3 == 0);

    // Exec reset must close the kernel peer end so a send to it fails with ECONNREFUSED.
    trap::necp_reset(trap::NecpReset::Exec);
    errno = 0;
    ssize_t s4 = send(ctl, "x", 1, MSG_DONTWAIT | MSG_NOSIGNAL);
    check("Exec closes ntstat peer", s4 < 0 && errno == ECONNREFUSED);
    close(ctl);
  }

  if (failures) {
    fprintf(stderr, "socktest: %d failed\n", failures);
    return 1;
  }
  printf("socktest: all ok\n");
  return 0;
}
