// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace idroid {

// Host::lock_ covers both the queue state and this short list of blocked readers.
// A wait borrows no Queue storage. The queue can move or disappear during a wait.
class QueueWaiters {
  struct Wait {
    uint64_t queue, through, reader;
    std::condition_variable changed;
    Wait* next;
  };
  Wait* head_ = nullptr;

 public:
  enum class Read { Ready, Closed, Timeout };

  // Only for a read-only view. Recheck the entire writer snapshot under
  // the queue lock, including on the last wake. A deadline is not a fence.
  template <typename Pending, typename Gone>
  Read wait_for_read(std::unique_lock<std::mutex>& lock, uint64_t reader,
                     const std::atomic<bool>& closed, Pending pending, Gone gone) {
    if (closed) return Read::Closed;
    auto writer = pending();
    if (!writer) return Read::Ready;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(500);
    constexpr auto kPeerCheck = std::chrono::milliseconds(100);
    auto next_check = start + kPeerCheck;
    for (;;) {
      wait_until(lock, writer->first, writer->second, std::min(deadline, next_check), reader);
      // If all connections are busy, no sibling may have reached detach yet.
      if (std::chrono::steady_clock::now() >= next_check) {
        lock.unlock();
        const bool lost = gone();
        lock.lock();
        if (lost) return Read::Closed;
        next_check = std::chrono::steady_clock::now() + kPeerCheck;
      }
      if (closed) return Read::Closed;
      writer = pending();
      if (!writer) return Read::Ready;
      if (std::chrono::steady_clock::now() >= deadline) return Read::Timeout;
    }
  }

  void wait_until(std::unique_lock<std::mutex>& lock, uint64_t queue, uint64_t through,
                  std::chrono::steady_clock::time_point deadline, uint64_t reader = 0) {
    Wait w{queue, through, reader, {}, head_};
    head_ = &w;
    w.changed.wait_until(lock, deadline);
    auto** slot = &head_;
    while (*slot != &w) slot = &(*slot)->next;
    *slot = w.next;
  }

  // All matching readers can proceed. They recheck the entire snapshot on wake.
  unsigned completed(uint64_t queue, uint64_t through) {
    unsigned count = 0;
    for (auto* w = head_; w; w = w->next) {
      if (w->queue != queue || w->through > through) continue;
      w->changed.notify_one();
      ++count;
    }
    return count;
  }

  // A closing reader must leave before detach can remove its own queues.
  // Plain CPU surface locks have no client and never take this wake.
  unsigned cancel(uint64_t reader) {
    if (!reader) return 0;
    unsigned count = 0;
    for (auto* w = head_; w; w = w->next) {
      if (w->reader != reader) continue;
      w->changed.notify_one();
      ++count;
    }
    return count;
  }

  // A block release can remove multiple queues. Recheck on every teardown path.
  void removed() {
    for (auto* w = head_; w; w = w->next) w->changed.notify_one();
  }
};

}  // namespace idroid
