// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace idroid::threads {

constexpr uint32_t kFlagWorkloop = 0x00400000;  // WQ_FLAG_THREAD_WORKLOOP
constexpr uint32_t kFlagKevent = 0x00080000;
constexpr uint32_t kFlagManager = 0x00100000;  // WQ_FLAG_THREAD_EVENT_MANAGER
constexpr uint32_t kFlagOvercommit = 0x00010000;

struct Request {
  uint32_t upcall_flags = 0;  // priority and overcommit bits; KEVENT for event delivery
  uint64_t wl_id = 0;     // WORKLOOP: the workloop to serve

  bool constrained() const {
    return !(upcall_flags & (kFlagOvercommit | kFlagKevent | kFlagWorkloop | kFlagManager));
  }
};

// Protected by g_wq_lock. Always dequeue the oldest eligible request, including
// when overcommit and event delivery must bypass a full constrained pool.
class PendingRequests {
 public:
  static constexpr uint32_t kCapacity = 1024;

  bool push(const Request& rq) {
    if (!count_) {
      front_ = rq;
      count_ = 1;
      return true;
    }
    if (count_ == kCapacity) return false;
    ++count_;
    if (rq.constrained()) {
      limited_[limited_tail_++ % kCapacity] = rq;
    } else {
      // Only the constrained requests already queued can precede this one.
      // Even across unsigned wrap the distance from limited_head_ to this
      // fence stays <= kCapacity until this ready request is consumed.
      const auto index = ready_tail_++ % kCapacity;
      fence_[index] = limited_tail_;
      ready_[index] = rq;
    }
    return true;
  }

  bool pop(bool allow_constrained, Request& out) {
    if (!count_) return false;
    if (!allow_constrained && front_.constrained()) {
      if (ready_head_ == ready_tail_) return false;
      out = ready_[ready_head_++ % kCapacity];
      --count_;
      return true;
    }
    out = front_;
    if (--count_ == 0) return true;

    // Promote the globally oldest remaining request, even if constrained.
    if (ready_head_ != ready_tail_ && limited_head_ == fence_[ready_head_ % kCapacity])
      front_ = ready_[ready_head_++ % kCapacity];
    else
      front_ = limited_[limited_head_++ % kCapacity];
    return true;
  }

  void clear() {
    count_ = 0;
    limited_head_ = limited_tail_ = ready_head_ = ready_tail_ = 0;
  }

 private:
  // A power of two keeps the slot index continuous when a counter wraps.
  static_assert(kCapacity <= UINT16_MAX && (kCapacity & (kCapacity - 1)) == 0);

  // Keep the counters together so reset and shallow queues never access
  // the arrays. A single request stays in front_.
  uint32_t count_ = 0;
  uint16_t limited_head_ = 0, limited_tail_ = 0;
  uint16_t ready_head_ = 0, ready_tail_ = 0;
  Request front_{};
  Request limited_[kCapacity]{}, ready_[kCapacity]{};
  uint16_t fence_[kCapacity]{};
};

}  // namespace idroid::threads
