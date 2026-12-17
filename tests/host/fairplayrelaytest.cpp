// SPDX-License-Identifier: GPL-3.0-or-later

// Real Next relay transport, synthetic bytes and error replies only. The pinned
// reference is the production #258 fix; no identity or cryptographic call runs.
#ifndef IDROID_RELAY_SOURCE
#define IDROID_RELAY_SOURCE "../../kernel/fairplay.cpp"
#endif
#include IDROID_RELAY_SOURCE

#include <chrono>
#include <thread>

static char socket_path[128];
namespace idroid::path {
int resolve(const char* name, bool, char* out, char*, const char*, bool) {
  if (strcmp(name, "/var/run/idroid-fairplay.sock")) abort();
  strcpy(out, socket_path);
  return 0;
}
}

static bool exchange(const std::vector<uint8_t>& reply, unsigned pause_ms,
                     bool expected, uint32_t expected_status,
                     const std::vector<uint8_t>& expected_body) {
  int listener = socket(AF_UNIX, SOCK_STREAM, 0);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  strcpy(address.sun_path, socket_path);
  if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) ||
      listen(listener, 1)) abort();
  bool request_ok = false;
  std::thread peer([&] {
    int fd = accept(listener, nullptr, nullptr);
    if (fd < 0) abort();
    uint8_t request[15]{};
    // selector=40, input_length=3, output_capacity=4: no transaction id.
    const uint8_t wanted[] = {40,0,0,0, 3,0,0,0, 4,0,0,0, 1,2,3};
    request_ok = recv(fd, request, sizeof request, MSG_WAITALL) == sizeof request &&
                 !memcmp(request, wanted, sizeof wanted);
    if (pause_ms) std::this_thread::sleep_for(std::chrono::milliseconds(pause_ms));
    if (!reply.empty()) (void)send(fd, reply.data(), reply.size(), MSG_NOSIGNAL);
    close(fd);
  });
  uint32_t status = 0x12345678;
  std::vector<uint8_t> output;
  bool received = idroid::fairplay::try_userspace_relay(40, {1,2,3}, 4, &status, &output);
  peer.join();
  close(listener);
  unlink(socket_path);
  return request_ok && received == expected &&
         (!expected || (status == expected_status && output == expected_body));
}

int main() {
  char directory[] = "/tmp/idroid-relay-XXXXXX";
  if (!mkdtemp(directory)) return 1;
  snprintf(socket_path, sizeof socket_path, "%s/relay.sock", directory);
  // 0xe00002d8 (NotReady), native little-endian status and byte count.
  bool ok = exchange({0xd8,0x02,0x00,0xe0, 0,0,0,0}, 0, true, 0xe00002d8, {});
  ok = exchange({0xc7,0x02,0x00,0xe0, 3,0,0,0, 7,8,9}, 0,
                true, 0xe00002c7, {}) && ok;
  ok = exchange({0x00,0x00,0x00,0x00, 8,0,0,0}, 0,
                true, idroid::fairplay::kIOReturnNoSpace, {}) && ok;
  ok = exchange({0xc2,0x02,0x00,0xe0, 0xff,0xff,0xff,0xff}, 0,
                true, idroid::fairplay::kIOReturnBadArgument, {}) && ok;
  ok = exchange({}, 0, false, 0, {}) && ok;
  ok = exchange({0xd8,0x02,0x00,0xe0}, 0, false, 0, {}) && ok;
  ok = exchange({0xc7,0x02,0x00,0xe0, 4,0,0,0, 7,8}, 0, false, 0, {}) && ok;
  ok = exchange({}, 400, false, 0, {}) && ok;
  rmdir(directory);
  puts(ok ? "Next Unix relay framing/errors/disconnect/timeout: ok" :
            "Next Unix relay framing/errors/disconnect/timeout: FAILED");
  return ok ? 0 : 1;
}
