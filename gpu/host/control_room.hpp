// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>

namespace idroid {

// Keep condition variable setup off the ordinary uncontended path.
template <class Interrupts, class Room, class Kick>
[[gnu::noinline]] void wait_for_control_progress(std::mutex& irq_lock, Interrupts& interrupts,
                                                Room room, Kick kick) {
  for (unsigned retry = 0;; ++retry) {
    // A doorbell can raise an interrupt inline. Do not take irq_lock until
    // after calling into the device. The predicate then covers an early take.
    kick();
    std::unique_lock<std::mutex> hold(irq_lock);
    // Some takes raise no interrupt. Keep the old polling bounds, including
    // the backoff on long stalls. An unrelated interrupt cannot extend them.
    const auto limit = std::chrono::microseconds(retry < 100 ? 50 : 1000);
    if (interrupts.wait_for(hold, limit, room)) return;
  }
}

// The caller serializes producers with post_lock_. Only the device moves the
// consumer. A completion interrupt may indicate progress but never grants room.
template <class Interrupts, class Consumer, class Kick>
void wait_for_control_room(std::mutex& irq_lock, Interrupts& interrupts, uint64_t capacity,
                           uint64_t produced, uint64_t needed, Consumer consumer, Kick kick) {
  auto room = [=] { return capacity - (produced - consumer()) >= needed; };
  if (!room()) wait_for_control_progress(irq_lock, interrupts, room, kick);
}

}  // namespace idroid
