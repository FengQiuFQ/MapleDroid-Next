// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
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

  unsigned size() const { return count_; }

  // Immediately after a successful constrained push, still under g_wq_lock.
  // The runnable-cap recheck admitted this request; no fence observed it.
  void undo_constrained_push() {
    if (--count_) --limited_tail_;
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

  unsigned limited_count() const {
    return static_cast<uint16_t>(limited_tail_ - limited_head_) + (count_ && front_.constrained());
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

// A full queue must not lose the only wakeup behind a workloop's requested
// bit or a workq class reservation. Keep these requests under g_wq_lock,
// outside the ordinary slots: a returning servicer may collect the event
// before it reaches the front. Never look up a knote under this lock.
template <unsigned MaxWorkloops>
class EventOverflow {
 public:
  unsigned size() const { return count_; }

  bool push(PendingRequests& queue, const Request& rq) {
    const bool workq = (rq.upcall_flags & kFlagKevent) && !(rq.upcall_flags & kFlagWorkloop);
    const bool manager = rq.upcall_flags & kFlagManager;
    if (workq && queued_[manager]) return true;
    if (queue.push(rq)) return true;
    if (!(rq.upcall_flags & kFlagKevent) || count_ == kSlots) return false;

    // Save the end of each older stream. Distances stay <= kCapacity
    // across wrap: newer work cannot pass an eligible deferred event.
    const auto limited = queue.limited_count();
    auto& e = entries_[(head_ + count_++) % kSlots];
    e = {rq.wl_id, rq.upcall_flags, static_cast<uint16_t>(limited_done_ + limited),
         static_cast<uint16_t>(ready_done_ + PendingRequests::kCapacity - limited)};
    if (workq) queued_[manager] = true;
    return true;
  }

  bool pop(PendingRequests& queue, bool allow, Request& out, const std::atomic<bool> (&requested)[2]) {
    while (count_) {
      const auto& e = entries_[head_];
      if (e.ready != ready_done_ || (allow && e.limited != limited_done_)) {
        if (!queue.pop(allow, out)) return false;
        if (out.constrained()) ++limited_done_;
        else ++ready_done_;
        return true;
      }
      head_ = (head_ + 1) % kSlots;
      --count_;
      if (!(e.flags & kFlagWorkloop)) {
        const bool manager = e.flags & kFlagManager;
        queued_[manager] = false;
        if (!requested[manager].load()) continue;  // already rescanned
      }
      out = {e.flags, e.id};
      return true;
    }
    return queue.pop(allow, out);
  }

  void clear() {
    head_ = count_ = limited_done_ = ready_done_ = 0;
    queued_[0] = queued_[1] = false;
  }

 private:
  // A requested workloop cannot be reclaimed until collection. The
  // normal and manager classes each need at most one more slot.
  static constexpr unsigned kSlots = MaxWorkloops + 2;
  struct Event {
    uint64_t id;
    uint32_t flags;
    uint16_t limited, ready;
  };
  unsigned head_ = 0, count_ = 0;
  uint16_t limited_done_ = 0, ready_done_ = 0;
  bool queued_[2]{};
  Event entries_[kSlots]{};
};

}  // namespace idroid::threads
