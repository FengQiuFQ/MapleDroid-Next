// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "subscription.h"

// Next-side contract, not an Apple protocol. The backend must independently
// verify which native context owns this session, generation and lease.
// epoch is a local lifetime counter for that context, not a service key.
// Pass NULL without proof. A CT entry with matching RAT is not proof.
struct IDroidCTOwner {
  uint64_t session, epoch, active_since;
  uint32_t generation;
};

enum IDroidCTStep {
  IDROID_CT_IDLE, IDROID_CT_UNMAPPED, IDROID_CT_BIND, IDROID_CT_UPDATE,
  IDROID_CT_WITHDRAW, IDROID_CT_WAIT, IDROID_CT_ACKED
};

struct IDroidCTPublication {
  struct IDroidCTOwner owner;
  struct IDroidCellularLine requested;
  uint64_t ticket;
  enum IDroidCTStep pending;
};

// Zero means no receipt. The adapter returns the ticket only after success.
static inline enum IDroidCTStep idroid_ct_issue(struct IDroidCTPublication* p, enum IDroidCTStep step) {
  if (!++p->ticket) ++p->ticket;
  p->pending = step;
  return step;
}

// One serial queue, one zero-initialized state across reconnects. Reconcile
// on samples, loss (NULL source), deadline, proof changes and replies.
// Only a successful backend reply for the issued ticket counts as ack.
// WITHDRAW must fence all earlier writes. Never queue a replacement here:
// re-evaluate the latest dated sample and owner when the fence completes.
static inline enum IDroidCTStep idroid_ct_step(struct IDroidCTPublication* p,
    const struct IDroidSubscription* source, uint64_t now,
    const struct IDroidCTOwner* verified, uint64_t ack) {
  const struct IDroidCellularLine* line = source ? &source->watch.current : NULL;
  int live = line && source->session && source->active_since &&
             now < source->expires && idroid_subscription_live(source, now) &&
             idroid_valid_line(*line) && line->registration == IDROID_PS_REGISTERED;
  int mapped = live && verified && verified->epoch && verified->session == source->session &&
               verified->active_since == source->active_since && verified->generation == line->generation;

  if (p->pending == IDROID_CT_WITHDRAW) {
    if (ack != p->ticket) return IDROID_CT_WAIT;
    const struct IDroidCTOwner none = {0, 0, 0, 0};
    const struct IDroidCellularLine empty = {0, 0, 0};
    p->owner = none;
    p->requested = empty;
    p->pending = IDROID_CT_IDLE;
  }
  if (p->owner.epoch && (!mapped || p->owner.session != source->session ||
      p->owner.active_since != source->active_since ||
      p->owner.generation != line->generation || p->owner.epoch != verified->epoch)) {
    return idroid_ct_issue(p, IDROID_CT_WITHDRAW);
  }
  if (!mapped) return live ? IDROID_CT_UNMAPPED : IDROID_CT_IDLE;
  if (p->pending != IDROID_CT_IDLE) {
    if (ack != p->ticket) return IDROID_CT_WAIT;
    p->pending = IDROID_CT_IDLE;
  }
  if (p->owner.epoch && p->requested.technology == line->technology) return IDROID_CT_ACKED;
  enum IDroidCTStep step = p->owner.epoch ? IDROID_CT_UPDATE : IDROID_CT_BIND;
  p->owner = *verified;
  p->requested = *line;
  return idroid_ct_issue(p, step);
}
