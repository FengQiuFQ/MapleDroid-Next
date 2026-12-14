// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

// Next-private, not a CoreTelephony API. One active-data PS/WWAN observation,
// never a route, radio generation, SIM status or reason for loss of service.
enum PacketObservation { PS_UNAVAILABLE, PS_UNKNOWN, PS_NOT_REGISTERED, PS_REGISTERED };

static inline enum PacketObservation packet_response(int fd) {
  struct pollfd p = {fd, POLLIN, 0};
  char reply[2];
  if (poll(&p, 1, 1500) != 1 || !(p.revents & POLLIN) || read(fd, reply, sizeof reply) != 1)
    return PS_UNAVAILABLE;
  switch (reply[0]) {
    case '+': return PS_REGISTERED;
    case '-': return PS_NOT_REGISTERED;
    case '?': return PS_UNKNOWN;
    default: return PS_UNAVAILABLE;
  }
}

// Run off the UI thread. A delayed reader must not treat queued data as fresh.
static inline enum PacketObservation packet_observation(void) {
  struct timespec start, end;
  if (clock_gettime(CLOCK_MONOTONIC, &start)) return PS_UNAVAILABLE;
  int fd = open("/dev/idroid-ps", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return PS_UNAVAILABLE;
  enum PacketObservation value = packet_response(fd);
  close(fd);
  if (clock_gettime(CLOCK_MONOTONIC, &end)) return PS_UNAVAILABLE;
  long long ns = (end.tv_sec - start.tv_sec) * 1000000000LL + end.tv_nsec - start.tv_nsec;
  return ns >= 0 && ns < 1500000000LL ? value : PS_UNAVAILABLE;
}
