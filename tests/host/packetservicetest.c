// SPDX-License-Identifier: GPL-3.0-or-later
// Replay the Android fixture's exact bytes into the guest reader on Linux.
#include "../../guest/cellular/packet_service.h"
#include <assert.h>
#include <stdio.h>
#include <sys/socket.h>

static enum PacketObservation exchange(const char* bytes, size_t length) {
  int pair[2];
  assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0);
  assert(shutdown(pair[0], SHUT_WR) == 0);
  if (length) assert(write(pair[1], bytes, length) == (ssize_t)length);
  close(pair[1]);
  enum PacketObservation result = packet_response(pair[0]);
  close(pair[0]);
  return result;
}

int main(void) {
  int n = 0;
  for (int c; (c = getchar()) != EOF; ++n) {
    char byte = (char)c;
    assert(exchange(&byte, 1) == (c == '+' ? PS_REGISTERED : c == '-' ? PS_NOT_REGISTERED : PS_UNKNOWN));
  }
  assert(n > 0);
  assert(exchange(NULL, 0) == PS_UNAVAILABLE);
  assert(exchange("X", 1) == PS_UNAVAILABLE);
  assert(exchange("++", 2) == PS_UNAVAILABLE);
  assert(exchange("+??", 3) == PS_UNAVAILABLE);
  puts("PASS: one observation per open; EOF and malformed packets yield no observation");
  return 0;
}
