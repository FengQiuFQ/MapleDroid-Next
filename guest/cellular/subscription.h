// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string.h>
#include <time.h>

#include "binding.h"

// Earlier versions omitted the source lifetime. Reject mixed pairs.
enum { IDROID_WATCH_VERSION = 3 };
#define IDROID_WATCH_TIMEOUT_NS 3000000000ULL

// Start once. The native consumer supplies the callback, called on a
// serial queue with a borrowed line. NULL means the transport was lost.
void idroid_follow_lines(void);
// Main-queue CT work may run after the last sample or before the next tick.
int idroid_line_registered(void);
void idroid_line_changed(const struct IDroidCellularLine* line);

// Both endpoints live in the same guest. Date samples before reading the
// kernel; a late message must not renew a dead producer from its arrival time.
static inline uint64_t idroid_line_now(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
  return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

struct IDroidSubscription {
  struct IDroidLineWatch watch;
  uint64_t opened, sampled, expires;
};

static inline int idroid_line_fresh(uint64_t sampled, uint64_t now) {
  return sampled && now >= sampled && now - sampled < IDROID_WATCH_TIMEOUT_NS;
}

static inline int idroid_subscription_live(const struct IDroidSubscription* sub, uint64_t now) {
  return idroid_line_fresh(sub->sampled ? sub->sampled : sub->opened, now);
}

// Serial delivery. Return -1 to retire the connection. An explicit zero
// record withdraws without breaking it. Never dereference unaligned XPC data.
static inline int idroid_receive_line(struct IDroidSubscription* sub, const void* data, size_t size,
                                      uint64_t sampled, uint64_t now, struct IDroidCellularLine events[2]) {
  struct IDroidCellularSample sample;
  if (!data || size != sizeof sample || sampled < sub->opened || sampled <= sub->sampled ||
      !idroid_line_fresh(sampled, now) || !idroid_subscription_live(sub, now)) return -1;
  memcpy(&sample, data, sizeof sample);
  const struct IDroidCellularLine line = sample.line;
  const struct IDroidCellularLine empty = {0, 0, 0};
  if (!idroid_valid_line(line) && (line.generation || line.registration || line.technology)) return -1;
  if (!!line.generation != !!sample.remaining_ns ||
      sample.remaining_ns > IDROID_LINE_LEASE_MS * 1000000ULL) return -1;
  // The provider dates the snapshot before sysctl. Time spent in the
  // kernel, transport and client queues consumes the same remaining lease.
  uint64_t lifetime = sample.remaining_ns;
  if (lifetime > IDROID_WATCH_TIMEOUT_NS) lifetime = IDROID_WATCH_TIMEOUT_NS;
  int expired = sub->expires && now >= sub->expires;
  sub->sampled = sampled;
  sub->expires = lifetime > now - sampled ? sampled + lifetime : 0;
  int n = idroid_line_update(&sub->watch, sub->expires ? line : empty, events);
  // An identical heartbeat may arrive after expiry but before the timer.
  // The main queue could already have dropped the expired activation.
  if (expired && sub->expires) {
    events[0] = empty;
    events[1] = line;
    return 2;
  }
  return n;
}
