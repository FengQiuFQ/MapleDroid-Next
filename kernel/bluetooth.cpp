// SPDX-License-Identifier: GPL-3.0-or-later
#include "bluetooth.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "bluetooth_acl.h"
#include "identity.h"
#include "signals.h"

namespace idroid::bluetooth {
namespace {
std::mutex link_lock;
int pending = -1;
std::atomic<int> event_fd{-1};
ino_t event_inode = 0;
pid_t event_owner = 0;

int panel_radio() {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const char* name = panel_name();
  if (!name) {
    errno = EINVAL;
    return -1;
  }
  size_t n = strlen(name);
  memcpy(addr.sun_path + 1, name, n);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  ucred peer{};
  socklen_t size = sizeof peer;
  timeval timeout{2, 0};
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), offsetof(sockaddr_un, sun_path) + 1 + n) ||
      getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid() ||
      setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) ||
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout)) {
    close(fd);
    return -1;
  }
  return fd;
}

bool transfer(int fd, uint8_t* p, size_t size, bool sending) {
  while (size) {
    ssize_t n = sending ? send(fd, p, size, MSG_NOSIGNAL) : recv(fd, p, size, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n;
    size -= n;
  }
  return true;
}

// Bluetooth Core, Vol 4 parts A and E: H4 command and Command Complete.
// Only expose the capabilities modeled by the virtual controller.
void* controller(void* arg) {
  const int fd = static_cast<int>(reinterpret_cast<intptr_t>(arg));
  // Virtual local address until the guest configures it. No Android MAC lookup.
  uint8_t address[] = {2, 0, 0, 0x7a, 0xd2, 2};
  uint8_t header[4], params[255];
  uint8_t events[8]{}, le_events[8]{}, random_address[6]{}, scan[7]{};
  uint8_t eir[241]{}, name[248]{}, cod[3]{}, scan_enable = 0;
  uint8_t peer[7]{};
  bool listed = false;
  bool connecting = false, canceling = false, connected = false;
  uint8_t inquiry_mode = 0, pairing_mode = 0;
  uint8_t lp_scan[12]{}, scan_control[9]{};
  uint8_t host = 0;
  unsigned host_acl_limit = 251;
  unsigned default_policy = 0;
  AttAssembler att;
  bool scanning = false;
  using Clock = std::chrono::steady_clock;
  int radio = -1;
  uint8_t previous = 0;
  auto set_scanning = [&](bool enable) {
    scanning = enable;
    // Reassert explicit enables even within the stop grace period. The panel
    // coalesces live scans, but Android may have rejected the previous one.
    if (enable) previous = 0;
  };
  auto retry = Clock::now();
  auto stop_le = Clock::time_point::max();
  auto idle_close = Clock::time_point::max();
  for (;;) {
    if (!connected) att.reset();
    auto now = Clock::now();
    // bluetoothd switches scan profiles with a disable/enable pair.
    // Keep one Android registration during those transitions (scan quota).
    // Reports are still gated by the current HCI state below.
    if (scanning || !previous)
      stop_le = Clock::time_point::max();
    else if (stop_le == Clock::time_point::max())
      stop_le = now + std::chrono::seconds(3);
    uint8_t request = scanning || (previous && now < stop_le);
    if (radio < 0 && request && now >= retry) {
      radio = panel_radio();
      previous = 0;
      retry = Clock::now() + std::chrono::seconds(5);
    }
    if (radio >= 0 && request != previous) {
      if (!transfer(radio, &request, 1, true))
        shutdown(radio, SHUT_RDWR);  // Drain the common link-loss path below.
      else
        previous = request;
    }
    if (!request && radio >= 0 && !connecting && !connected) {
      // Keep recent scan results available for an immediately following connection.
      if (idle_close == Clock::time_point::max()) idle_close = now + std::chrono::milliseconds(1500);
      if (now >= idle_close) {
        close(radio);
        radio = -1;
        retry = now;
        idle_close = Clock::time_point::max();
      }
    } else
      idle_close = Clock::time_point::max();
    auto wake = std::min(stop_le, idle_close);
    if (radio < 0 && scanning) wake = std::min(wake, retry);
    if (wake != Clock::time_point::max() || radio >= 0) {
      int ms =
          wake == Clock::time_point::max()
              ? -1
              : std::max<int>(0, std::chrono::ceil<std::chrono::milliseconds>(wake - Clock::now()).count());
      pollfd input[] = {{fd, POLLIN, 0}, {radio, POLLIN, 0}};
      int ready = poll(input, 2, ms);
      if (ready < 0 && errno == EINTR) continue;
      if (ready < 0) break;
      if (ready && !input[0].revents) {
        uint8_t packet[258];
        if (!transfer(radio, packet, 3, false) || (packet[0] != 4 && packet[0] != 2) ||
            (packet[0] == 2 && (!transfer(radio, packet + 3, 2, false) || packet[4] || packet[3] > 251 ||
                                !transfer(radio, packet + 5, packet[3], false))) ||
            (packet[0] == 4 && !transfer(radio, packet + 3, packet[2], false))) {
          close(radio);
          radio = -1;
          previous = 0;
          if (connected) {
            uint8_t lost[] = {4, 5, 4, 0, 1, 0, 8};
            if (!transfer(fd, lost, sizeof lost, true)) break;
          } else if (connecting) {
            uint8_t fail[22] = {4, 62, 19, 1, static_cast<uint8_t>(canceling ? 2 : 0x3e)};
            if (!transfer(fd, fail, 3 + fail[2], true)) break;
          }
          connected = connecting = canceling = false;
          retry = Clock::now() + std::chrono::seconds(5);
          continue;
        }
        if (packet[0] == 2) {
          if (connected && packet[1] == 1 && packet[2] == 0x20 &&
              !send_att(
                  packet + 5, packet[3], host_acl_limit,
                  [fd](uint8_t* p, unsigned n) { return transfer(fd, p, n, true); }))
            break;
          continue;
        }
        if (packet[1] == 62 && packet[2] == 19 && packet[3] == 1 && connecting) {
          // A successful cancel obliges us to report Unknown Connection
          // Identifier, even if Android had already queued a successful link.
          if (canceling) {
            memset(packet + 4, 0, 18);
            packet[4] = 2;
          }
          connecting = canceling = false;
          connected = !packet[4];
          if (!transfer(fd, packet, 22, true)) break;
          continue;
        }
        if (packet[1] == 5 && packet[2] == 4 && connected) {
          connected = false;
          if (!transfer(fd, packet, 7, true)) break;
          continue;
        }
        const bool le = packet[1] == 0x3e && packet[2] >= 12 && packet[3] == 2 && packet[4] == 1 &&
                        packet[13] <= 31 && packet[2] == 12 + packet[13];
        if (le && scanning && !transfer(fd, packet, 3 + packet[2], true)) break;
        continue;
      }
      if (!ready) continue;
    }
    if (!transfer(fd, header, sizeof header, false)) break;
    if (header[0] == 2) {
      uint8_t high, payload[251];
      if (!transfer(fd, &high, 1, false) || high || header[3] > sizeof payload ||
          !transfer(fd, payload, header[3], false))
        break;
      const unsigned length = connected ? att.push(header[1] | (header[2] << 8), payload, header[3]) : 0;
      if (length && att.bytes[2] == 6) {
        if (!pairing_unsupported(host_acl_limit,
                                 [fd](uint8_t* p, unsigned n) { return transfer(fd, p, n, true); }))
          break;
      } else if (length) {
        att.bytes[2] = 6;
        att.bytes[3] = att.bytes[0];
        // Losing the panel link disconnects a peripheral, not the HCI controller.
        if (!transfer(radio, att.bytes + 2, length - 2, true)) shutdown(radio, SHUT_RDWR);
      }
      uint8_t ack[] = {4, 19, 5, 1, header[1], static_cast<uint8_t>(header[2] & 15), 1, 0};
      if (!transfer(fd, ack, sizeof ack, true)) break;
      continue;
    }
    if (header[0] != 1 || !transfer(fd, params, header[3], false)) break;
    const unsigned op = header[1] | (header[2] << 8);
    uint8_t event[258] = {4, 0x0e, 4, 1, header[1], header[2], 0};
    uint8_t* data = event + 7;
    switch (op) {
      case 0x080e:  // Read Default Link Policy Settings
        data[0] = default_policy;
        data[1] = default_policy >> 8;
        event[2] += 2;
        break;
      case 0x080f:
        if (header[3] == 2)
          default_policy = params[0] | (params[1] << 8);
        else
          event[6] = 0x12;
        break;
      case 0x0401:  // Inquiry
      case 0x0405:  // Create Connection (BR/EDR)
      case 0x0419: {  // Remote Name Request
        // Never start device-wide discovery or a classic connection on Android.
        uint8_t status[] = {4, 15, 4, 0x11, 1, header[1], header[2]};
        if (!transfer(fd, status, sizeof status, true)) goto finished;
        continue;
      }
      case 0x2043:
      case 0x200d: {
        const bool ext = op == 0x2043;
        const int offset = ext ? 2 : 5;
        uint8_t status[] = {4, 15, 4, 0, 1, header[1], header[2]};
        if (radio < 0 || connecting || connected)
          status[3] = 12;
        else if (header[3] < (ext ? 26 : 25))
          status[3] = 18;
        else {
          bool filter = params[ext ? 0 : 4];
          uint8_t command[8] = {4};
          if (filter && !listed)
            status[3] = 12;
          else {
            memcpy(command + 1, filter ? peer : params + offset, 7);
            connecting = transfer(radio, command, sizeof command, true);
            if (!connecting) status[3] = 3;
          }
        }
        if (!transfer(fd, status, sizeof status, true)) goto finished;
        continue;
      }
      case 0x0406:
      case 0x200e: {
        uint8_t cancel = 5;
        if (op == 0x0406 && (header[3] != 3 || params[0] != 1 || params[1]))
          event[6] = 2;
        else if (op == 0x200e && header[3] != 0)
          event[6] = 0x12;
        else if (op == 0x200e && (!connecting || canceling))
          event[6] = 0x0c;
        else if ((op == 0x0406 && !connected) || !transfer(radio, &cancel, 1, true))
          event[6] = 2;
        else if (op == 0x200e)
          canceling = true;
        if (op == 0x200e) break;
        uint8_t status[] = {4, 15, 4, event[6], 1, 6, 4};
        if (!transfer(fd, status, sizeof status, true)) goto finished;
        continue;
      }
      case 0x041d: {
        // Version of the virtual GATT endpoint. Android hides the remote LMP version.
        uint8_t status[] = {4, 15, 4, static_cast<uint8_t>(connected ? 0 : 2), 1, 29, 4};
        uint8_t version[] = {4, 12, 8, 0, 1, 0, 9, 255, 255, 0, 0};
        if (!transfer(fd, status, sizeof status, true) ||
            (connected && !transfer(fd, version, sizeof version, true)))
          goto finished;
        continue;
      }
      case 0x2016: {
        uint8_t status[] = {4, 15, 4, static_cast<uint8_t>(connected ? 0 : 2), 1, 22, 32};
        uint8_t features[15] = {4, 62, 12, 4, 0, 1, 0};
        if (!transfer(fd, status, sizeof status, true) ||
            (connected && !transfer(fd, features, sizeof features, true)))
          goto finished;
        continue;
      }
      case 0x0c55:
        data[0] = pairing_mode;
        event[2]++;
        break;
      case 0x0c56:
        if (header[3] == 1 && params[0] <= 1) {
          pairing_mode = params[0];
          host = (host & ~1u) | pairing_mode;
        } else
          event[6] = 0x12;
        break;
      case 0x0c44:
        data[0] = inquiry_mode;
        event[2]++;
        break;
      case 0x0c45:
        if (header[3] == 1 && params[0] <= 2)
          inquiry_mode = params[0];
        else
          event[6] = 0x12;
        break;
      case 0xfe3b:
        if (header[3] != 1)
          event[6] = 0x12;
        else
          event[2] += 248;  // Empty profiling counters.
        break;
      case 0xfe29:
        if (header[3] == sizeof scan_control)
          memcpy(scan_control, params, sizeof scan_control);
        else
          event[6] = 0x12;
        if (!event[6]) set_scanning(scan_control[0] != 0);
        break;
      case 0xfe37:  // 24B156 leScanParamsLPCoreCb
        if (header[3] == sizeof lp_scan)
          memcpy(lp_scan, params, sizeof lp_scan);
        else
          event[6] = 0x12;
        break;
      case 0xfce2:
        if (header[3] < 4 || header[3] > 251) {
          event[6] = 0x12;
          break;
        }
        // Echo the 24B156 configuration record. No physical power state.
        memcpy(data, params, header[3]);
        event[2] += header[3];
        break;
      case 0xfc01:  // Broadcom Write BD_ADDR
        if (header[3] == 6)
          memcpy(address, params, 6);
        else
          event[6] = 0x12;
        break;
      case 0x0c03:
        default_policy = 0;
        host_acl_limit = 251;
        if (radio >= 0) {
          close(radio);
          radio = -1;
          previous = 0;
          retry = Clock::now();
        }
        connected = connecting = canceling = false;
        listed = false;
        scanning = false;
        memset(events, 0, sizeof events);
        memset(le_events, 0, sizeof le_events);
        break;
      case 0x0c01:
      case 0x2001:
        if (header[3] == 8)
          memcpy(op == 0x0c01 ? events : le_events, params, 8);
        else
          event[6] = 0x12;
        break;
      case 0x1001:  // Read Local Version Information
        data[0] = data[3] = 9;
        data[4] = 0x0f;
        event[2] += 8;
        break;
      case 0x1002:  // Read Local Supported Commands (Core Vol 4 E, 6.27)
        data[0] = 0x20;  // Disconnect
        data[2] = 0x80;  // Remote version
        data[5] = 0xd8;
        data[7] = 0xc3;
        data[9] = 0x03;
        data[10] = 0x60;
        data[12] = 0xc0;
        data[14] = 0xe8;
        data[15] = 0x02;
        data[17] = 0x63;
        data[18] = 0x08;
        data[24] = 0x40;
        data[25] = 0x17;
        data[26] = 0xfc;
        data[27] = 0xa3;
        data[28] = 0x08;
        data[37] = 0xe0;
        event[2] += 64;
        break;
      case 0x1003:  // Read Local Supported Features: BR/EDR and LE
        data[3] = 0x40;
        data[4] = 0x40;
        data[6] = 1;
        data[7] = 0x80;
        event[2] += 8;
        break;
      case 0x1004:
        if (header[3] != 1 || params[0] > 2) {
          event[6] = 0x12;
          break;
        }
        data[0] = params[0];
        data[1] = 2;
        if (!params[0]) {
          data[5] = 0x40;
          data[6] = 0x40;
          data[8] = 1;
          data[9] = 0x80;
        }
        event[2] += 10;
        if (params[0] == 1) data[2] = host;
        break;
      case 0x0c6d:
        if (header[3] != 2)
          event[6] = 0x12;
        else
          host = (pairing_mode & 1) | (params[0] << 1) | (params[1] << 2);
        break;
      case 0x0c33:
        if (header[3] == 7) {
          unsigned limit = params[0] | (params[1] << 8);
          host_acl_limit = limit >= 4 ? std::min(limit, 251u) : 251;
        } else
          event[6] = 0x12;
        break;
      case 0x0c31:
        // No ACL/SCO packets to flow-control in discovery mode.
        if (header[3] != 1 || params[0] > 3) event[6] = 0x12;
        break;
      case 0x0c35:  // Host Number Of Completed Packets has no completion event.
        if (header[3] && header[3] == 1 + 4 * params[0]) continue;
        event[6] = 0x12;
        break;
      case 0x0c5b:
        // No synchronous data errors in discovery mode.
        if (header[3] != 1 || params[0] > 1) event[6] = 0x12;
        break;
      case 0x0c13:
        if (header[3] == sizeof name)
          memcpy(name, params, sizeof name);
        else
          event[6] = 0x12;
        break;
      case 0x0c14:  // Read Local Name
        // Settings can ask before bluetoothd issues Write Local Name. Use the
        // guest's hostname for an empty controller, never the Android name.
        if (name[0]) {
          memcpy(data, name, sizeof name);
        } else {
          const auto& hostname = identity::get().hostname;
          memcpy(data, hostname, strnlen(hostname, sizeof hostname));
        }
        event[2] += sizeof name;
        break;
      case 0x0c23:
        memcpy(data, cod, 3);
        event[2] += 3;
        break;
      case 0x0c24:
        if (header[3] == 3)
          memcpy(cod, params, 3);
        else
          event[6] = 0x12;
        break;
      case 0x0c19:
        data[0] = scan_enable;
        event[2]++;
        break;
      case 0x0c1a:
        if (header[3] == 1 && params[0] <= 3)
          scan_enable = params[0];
        else
          event[6] = 0x12;
        break;
      case 0x0c51:
        memcpy(data, eir, sizeof eir);
        event[2] += sizeof eir;
        break;
      case 0x0c52:
        if (header[3] == sizeof eir)
          memcpy(eir, params, sizeof eir);
        else
          event[6] = 0x12;
        break;
      case 0x1005:  // Read Buffer Size
        data[0] = 0xfb;
        data[3] = 4;
        event[2] += 7;
        break;
      case 0x1009:
        memcpy(data, address, 6);
        event[2] += 6;
        break;
      case 0x2002:  // LE Read Buffer Size
        data[0] = 0xfb;
        data[2] = 4;
        event[2] += 3;
        break;
      case 0x2003:
        event[2] += 8;
        break;
      case 0x2005:
        if (header[3] == 6)
          memcpy(random_address, params, 6);
        else
          event[6] = 0x12;
        break;
      case 0x2041:
        if (scanning)
          event[6] = 0x0c;
        else if (header[3] == 8 && params[2] == 1) {
          memcpy(scan, params + 3, 5);
          memcpy(scan + 5, params, 2);
        } else
          event[6] = 0x12;
        break;
      case 0x2042:
        if (header[3] != 6 || params[0] > 1)
          event[6] = 0x12;
        else
          set_scanning(params[0]);
        break;
      case 0x200b:
        if (scanning)
          event[6] = 0x0c;
        else if (header[3] == 7)
          memcpy(scan, params, 7);
        else
          event[6] = 0x12;
        break;
      case 0x200c:
        if (header[3] != 2 || params[0] > 1 || params[1] > 1)
          event[6] = 0x12;
        else
          set_scanning(params[0]);
        break;
      case 0x200f:
        data[0] = 1;
        event[2]++;
        break;
      case 0x2010:
        listed = false;
        break;
      case 0x2011:
        if (header[3] != 7)
          event[6] = 0x12;
        else if (listed && memcmp(peer, params, 7))
          event[6] = 7;
        else {
          memcpy(peer, params, 7);
          listed = true;
        }
        break;
      case 0x2012:
        if (header[3] != 7 || !listed || memcmp(peer, params, 7))
          event[6] = 0x12;
        else
          listed = false;
        break;
      case 0x2018:
        if (getrandom(data, 8, 0) != 8) event[6] = 3;
        event[2] += 8;
        break;
      case 0x201c:
        data[0] = 0xf0;
        data[2] = 0xf0;
        event[2] += 8;
        break;  // Passive and active scanning
      default:
        event[6] = 1;
        break;  // Unknown HCI Command
    }
    if (!transfer(fd, event, event[2] + 3, true)) break;
  }
finished:
  if (radio >= 0) close(radio);
  close(fd);
  return nullptr;
}
}  // namespace

// Linux close alone leaves select on another thread waiting on the socket.
// Wake the VIRT reader before bluetoothd joins it during a power cycle.
void closing(int fd) {
  if (event_fd.load(std::memory_order_relaxed) != fd) return;
  std::lock_guard<std::mutex> lock(link_lock);
  if (event_fd != fd || event_owner != getpid()) return;
  event_fd = -1;
  struct stat st {};
  if (!fstat(fd, &st) && S_ISSOCK(st.st_mode) && st.st_ino == event_inode) shutdown(fd, SHUT_RDWR);
}

// 24B156 VIRT opens -in for commands and -out for events, in that order.
int open_endpoint(const char* path) {
  std::lock_guard<std::mutex> lock(link_lock);
  if (!strcmp(path, "/dev/idroid-bt-out")) {
    if (pending < 0) {
      errno = ENXIO;
      return -1;
    }
    int fd = pending;
    pending = -1;
    struct stat st {};
    if (!fstat(fd, &st)) {
      event_inode = st.st_ino;
      event_owner = getpid();
      event_fd = fd;
    }
    return fd;
  }
  if (pending >= 0) {
    close(pending);
    pending = -1;
  }
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return -1;
  pending = fcntl(pair[0], F_DUPFD_CLOEXEC, 0);
  pthread_t thread;
  int err = pending < 0 ? errno
                        : create_host_thread(&thread, nullptr, controller,
                                             reinterpret_cast<void*>(static_cast<intptr_t>(pair[1])));
  if (err) {
    if (pending >= 0) close(pending);
    pending = -1;
    close(pair[0]);
    close(pair[1]);
    errno = err;
    return -1;
  }
  pthread_detach(thread);
  return pair[0];
}
}  // namespace idroid::bluetooth
