// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Read-only wire names: Barnabe Jouanard, tiann/iDroid #2419, 30eb288d,
// guest/telephony/ct_status_xpc.m. No SIM context, identity or status defaults.
#include <errno.h>
#include <string.h>
#include <xpc/xpc.h>

#include "subscription.h"

// Only the RAT in the current PS/WWAN observation is known here. In particular,
// registered PS is not proof of active data, roaming, SIM readiness or voice
// registration. Leave those fields absent, including on a successful RAT read.
static inline void idroid_ct_status_reply(xpc_object_t request, xpc_object_t reply,
                                          const struct IDroidSubscription* source, uint64_t now) {
  const char* operation = xpc_dictionary_get_string(request, "kRequest");
  const char* field = NULL;
  if (operation && !strcmp(operation, "kGetDataStatus"))
    field = "kCTRegistrationRadioAccessTechnology";
  else if (operation && !strcmp(operation, "kRegistrationGetProperty"))
    field = "kRegistrationRAT";
  int error = !operation ? EINVAL : field ? ENODATA : ENOTSUP;
  const char* rat = NULL;
  if (field && source && source->session &&
      source->expires > now && idroid_subscription_live(source, now) &&
      idroid_valid_line(source->watch.current)) {
    const struct IDroidCellularLine line = source->watch.current;
    if (line.registration == IDROID_PS_UNREGISTERED) rat = "NONE";
    else if (source->active_since && line.technology == IDROID_RAT_LTE) rat = "LTE";
    else if (source->active_since && line.technology == IDROID_RAT_NR) rat = "5G";
  }
  if (rat) xpc_dictionary_set_string(reply, field, rat);
  xpc_dictionary_set_int64(reply, "kError", rat ? 0 : error);
}
