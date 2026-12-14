// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone Android arm64 test. Link only kernel/bluetooth.cpp, -pthread.
#include "../../kernel/bluetooth.h"
#include "../../kernel/identity.h"

#ifdef NDEBUG
#error Compile this test with assertions enabled
#endif
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

namespace idroid {
const identity::Identity& identity::get() {
  static const Identity phone{};
  return phone;
}

int create_host_thread(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
  return pthread_create(thread, attr, start, arg);
}
}  // namespace idroid

template <size_t N>
void put(int fd, const unsigned char (&p)[N]) {
  assert(send(fd, p, N, MSG_NOSIGNAL) == N);
}
template <size_t N>
void expect(int fd, const unsigned char (&p)[N]) {
  unsigned char got[N];
  assert(recv(fd, got, N, MSG_WAITALL) == N);
  assert(!memcmp(got, p, N));
}

int main() {
  alarm(5);
  int server = socket(AF_UNIX, SOCK_STREAM, 0);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  snprintf(addr.sun_path + 1, sizeof(addr.sun_path) - 1, "bt-test-%d", getpid());
  setenv("IDROID_BT_SOCKET", addr.sun_path + 1, 1);
  const size_t len = offsetof(sockaddr_un, sun_path) + 1 + strlen(addr.sun_path + 1);
  assert(bind(server, reinterpret_cast<sockaddr*>(&addr), len) == 0);
  assert(listen(server, 1) == 0);
  int in = idroid::bluetooth::open_endpoint("/dev/idroid-bt-in");
  int out = idroid::bluetooth::open_endpoint("/dev/idroid-bt-out");
  assert(in >= 0 && out >= 0);
  auto read_name = [&](const char* value) {
    unsigned char event[255] = {4, 14, 252, 1, 0x14, 12, 0};
    memcpy(event + 7, value, strlen(value));
    put(in, {1, 0x14, 12, 0});
    expect(out, event);
  };
  auto write_name = [&](const char* value) {
    unsigned char cmd[252] = {1, 0x13, 12, 248};
    memcpy(cmd + 4, value, strlen(value));
    put(in, cmd);
    expect(out, {4, 14, 4, 1, 0x13, 12, 0});
  };
  read_name("iPhone");
  write_name("Guest 设备");
  read_name("Guest 设备");
  write_name("");
  read_name("iPhone");
  put(in, {1, 12, 32, 2, 1, 0});
  expect(out, {4, 14, 4, 1, 12, 32, 0});
  int radio = accept(server, nullptr, nullptr);
  assert(radio >= 0);
  expect(radio, {1});
  auto connect = [&] {
    unsigned char create[29] = {1, 13, 32, 25};
    put(in, create);
    expect(out, {4, 15, 4, 0, 1, 13, 32});
    expect(radio, {4, 0, 0, 0, 0, 0, 0, 0});
  };
  unsigned char success[22] = {4, 62, 19, 1, 0, 1};
  unsigned char canceled[22] = {4, 62, 19, 1, 2};
  for (int i = 0; i < 2; ++i) {
    connect();
    put(in, {1, 14, 32, 0});
    expect(out, {4, 14, 4, 1, 14, 32, 0});
    expect(radio, {5});
    if (i == 0) {
      unsigned char fail[22] = {4, 62, 19, 1, 62, 1};
      put(radio, fail);
    } else {
      put(radio, success); // physical completion crossed the cancel
      put(radio, {4, 5, 4, 0, 1, 0, 19});
    }
    expect(out, canceled);
  }
  connect();
  put(radio, success);
  expect(out, success);
  put(in, {1, 53, 12, 5, 1, 1, 0, 1, 0}); // no response
  put(in, {2, 1, 0, 11, 0, 7, 0, 6, 0, 1, 3, 0, 1, 16, 1, 1});
  expect(out, {2, 1, 32, 6, 0, 2, 0, 6, 0, 5, 5});
  expect(out, {4, 19, 5, 1, 1, 0, 1, 0});
  put(in, {2, 1, 0, 7, 0, 3, 0, 4, 0, 2, 23, 0});
  expect(radio, {6, 3, 2, 23, 0});
  expect(out, {4, 19, 5, 1, 1, 0, 1, 0});
  assert(shutdown(radio, SHUT_RD) == 0);
  put(in, {2, 1, 0, 7, 0, 3, 0, 4, 0, 2, 23, 0});
  expect(out, {4, 19, 5, 1, 1, 0, 1, 0});
  expect(out, {4, 5, 4, 0, 1, 0, 8});
  put(in, {1, 12, 32, 2, 0, 0});
  expect(out, {4, 14, 4, 1, 12, 32, 0});
  close(in);
  close(out);
  close(radio);
  close(server);
  puts("PASS HCI cancel, SMP, ATT, link loss and live controller");
}
