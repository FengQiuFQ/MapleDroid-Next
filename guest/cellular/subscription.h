// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string.h>
#include <time.h>

#include "binding.h"

// Version 1 sent undated changes only; do not interpret them as renewals.
enum { IDROID_WATCH_VERSION = 2 };

// Start once. The native consumer supplies the callback, called on a
// serial queue with a borrowed line. NULL means the transport was lost.
void idroid_follow_lines(void);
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
  uint64_t opened, sampled;
};

static inline int idroid_line_fresh(uint64_t sampled, uint64_t now) {
  return sampled && now >= sampled && now - sampled < 3000000000ULL;
}

static inline int idroid_subscription_live(const struct IDroidSubscription* sub, uint64_t now) {
  return idroid_line_fresh(sub->sampled ? sub->sampled : sub->opened, now);
}

// Serial delivery. Return -1 to retire the connection. An explicit zero
// record withdraws without breaking it. Never dereference unaligned XPC data.
static inline int idroid_receive_line(struct IDroidSubscription* sub, const void* data, size_t size,
                                      uint64_t sampled, uint64_t now, struct IDroidCellularLine events[2]) {
  struct IDroidCellularLine line;
  if (!data || size != sizeof line || sampled < sub->opened || sampled <= sub->sampled ||
      !idroid_line_fresh(sampled, now) || !idroid_subscription_live(sub, now)) return -1;
  memcpy(&line, data, sizeof line);
  if (!idroid_valid_line(line) && (line.generation || line.registration || line.technology)) return -1;
  sub->sampled = sampled;
  return idroid_line_update(&sub->watch, line, events);
}
