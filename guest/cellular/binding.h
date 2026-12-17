// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../../kernel/cellular.h"

// One serial watch per connection. A zero snapshot means withdraw, not
// "unregistered". The first event always states whether a binding exists.
struct IDroidLineWatch {
  struct IDroidCellularLine current;
  int started;
};

// At most two ordered events: retire the old generation before a replacement,
// even when registration and RAT look identical across a subscription change.
static inline int idroid_line_update(struct IDroidLineWatch* watch, struct IDroidCellularLine next,
                                     struct IDroidCellularLine events[2]) {
  const struct IDroidCellularLine empty = {0, 0, 0};
  const struct IDroidCellularLine old = watch->current;
  if (!idroid_valid_line(next)) next = empty;
  if (watch->started && old.generation == next.generation && old.registration == next.registration &&
      old.technology == next.technology) return 0;
  int count = 0;
  if (old.generation && next.generation && old.generation != next.generation) events[count++] = empty;
  events[count++] = next;
  watch->current = next;
  watch->started = 1;
  return count;
}
