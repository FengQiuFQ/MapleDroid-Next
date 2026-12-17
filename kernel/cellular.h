// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Next's own ABI, not a CT service identifier or a SIM slot. Each uninterrupted
// observation has a boot-local generation. ENOENT or a different generation
// revokes the previous binding, even if its registration and RAT were identical.
#define IDROID_CELLULAR_NAME "net.idroid.cellular"
enum { IDROID_PS_UNREGISTERED = 1, IDROID_PS_REGISTERED = 2 };
enum { IDROID_RAT_UNKNOWN = 0, IDROID_RAT_LTE = 1, IDROID_RAT_NR = 2 };

struct IDroidCellularLine {
  uint32_t generation;
  uint16_t registration;
  uint16_t technology;
};

// Private sysctl and watch v3. Pass a duration across the clock boundary.
// Re-reading a line must never renew the host's ownership check.
enum { IDROID_LINE_LEASE_MS = 5000 };
struct IDroidCellularSample {
  struct IDroidCellularLine line;
  uint64_t remaining_ns;
};

static inline int idroid_valid_line(struct IDroidCellularLine line) {
  if (!line.generation) return 0;
  if (line.registration == IDROID_PS_UNREGISTERED) return line.technology == IDROID_RAT_UNKNOWN;
  return line.registration == IDROID_PS_REGISTERED && line.technology <= IDROID_RAT_NR;
}
