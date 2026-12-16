// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gpu/host/queue_waiters.hpp"
#include "../../gpu/host/surface_writes.hpp"

#include <cassert>
#include <thread>
#include <vector>

static void test_read_deadline() {
  using Read = idroid::QueueWaiters::Read;
  idroid::QueueWaiters waiting;
  std::mutex mutex;
  std::unique_lock<std::mutex> lock(mutex);
  std::atomic<bool> closed{false};
  idroid::SurfaceWrites::Targets writers;
  writers.add({1, 72});
  writers.add({1, 73});
  writers.add({2, 9});
  uint64_t complete[] = {0, 72, 9};
  auto pending = [&] {
    assert(lock.owns_lock());
    return writers.pending([&](uint64_t q, uint64_t seq) { return complete[q] < seq; });
  };
  unsigned probes = 0;
  auto peer_gone = [&] {
    assert(!lock.owns_lock());
    ++probes;
    return false;
  };

  // A stalled writer is not a completed write. A later create can retry.
  assert(waiting.wait_for_read(lock, 7, closed, pending, peer_gone) == Read::Timeout);
  assert(lock.owns_lock() && waiting.completed(1, 73) == 0);
  complete[1] = 73;
  probes = 0;
  assert(waiting.wait_for_read(lock, 7, closed, pending, peer_gone) == Read::Ready);
  assert(!probes);
  closed = true;
  assert(waiting.wait_for_read(lock, 7, closed, pending, peer_gone) == Read::Closed);
  closed = false;
  complete[2] = 8;
  assert(waiting.wait_for_read(lock, 7, closed, pending, [] { return true; }) == Read::Closed);
  assert(lock.owns_lock() && waiting.completed(2, 9) == 0);

  // Completing the first queue must not authorize the second queue's old image.
  complete[1] = 72;
  complete[2] = 8;
  auto first_queue_finishes = [&] {
    assert(!lock.owns_lock());
    complete[1] = 73;  // only this test thread accesses these synthetic counters
    return false;
  };
  assert(waiting.wait_for_read(lock, 7, closed, pending, first_queue_finishes) == Read::Timeout);
  assert(lock.owns_lock() && complete[1] == 73 && complete[2] == 8);
  // Retry after the remaining writer completes; no stale waiter or peer probe.
  complete[2] = 9;
  probes = 0;
  assert(waiting.wait_for_read(lock, 7, closed, pending, peer_gone) == Read::Ready);
  assert(!probes && waiting.completed(2, 9) == 0);
}

int main() {
  test_read_deadline();
  using namespace std::chrono;
  idroid::QueueWaiters waiting;
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<std::thread> workers;
  unsigned ready = 0, done = 0;
  uint64_t complete = 0;
  bool removed = false;
  auto reader = [&](uint64_t queue, uint64_t seq) {
    std::unique_lock<std::mutex> lock(mutex);
    ++ready;
    changed.notify_one();
    const auto end = steady_clock::now() + seconds(5);
    while (!removed && (queue != 1 || complete < seq)) {
      assert(steady_clock::now() < end);
      waiting.wait_until(lock, queue, seq, end);
    }
    ++done;
    changed.notify_one();
  };
  workers.emplace_back(reader, 1, 3);
  workers.emplace_back(reader, 1, 3);
  workers.emplace_back(reader, 1, 4);
  workers.emplace_back(reader, 2, 3);
  std::unique_lock<std::mutex> lock(mutex);
  assert(changed.wait_for(lock, seconds(5), [&] { return ready == 4; }));
  assert(waiting.completed(1, 2) == 0 && waiting.completed(3, 9) == 0);
  complete = 3;
  assert(waiting.completed(1, complete) == 2);
  assert(changed.wait_for(lock, seconds(5), [&] { return done == 2; }));
  complete = 4;
  assert(waiting.completed(1, complete) == 1);
  assert(changed.wait_for(lock, seconds(5), [&] { return done == 3; }));
  removed = true;
  waiting.removed();
  lock.unlock();
  for (auto& t : workers) t.join();
  lock.lock();
  assert(done == 4);
  waiting.wait_until(lock, 2, 42, steady_clock::now() + milliseconds(1));
  assert(waiting.completed(2, 100) == 0);
  waiting.removed();

  // Two clients and a plain CPU lock looking at the same writer. Closing the
  // reader is neither a completion nor a teardown of the writer.
  ready = done = 0;
  bool closing = false, finished = false;
  workers.clear();
  for (unsigned id : {7u, 7u, 8u, 0u}) {
    workers.emplace_back([&, id] {
      std::unique_lock<std::mutex> guard(mutex);
      ++ready;
      changed.notify_one();
      const auto end = steady_clock::now() + seconds(5);
      while (!finished && !(id == 7 && closing)) {
        assert(steady_clock::now() < end);
        waiting.wait_until(guard, 42, 9, end, id);
      }
      ++done;
      changed.notify_one();
    });
  }
  assert(changed.wait_for(lock, seconds(5), [&] { return ready == 4; }));
  assert(waiting.cancel(0) == 0 && waiting.cancel(9) == 0);
  closing = true;
  assert(waiting.cancel(7) == 2);
  assert(changed.wait_for(lock, seconds(5), [&] { return done == 2; }));
  assert(waiting.cancel(7) == 0 && waiting.completed(42, 8) == 0);
  finished = true;
  assert(waiting.completed(42, 9) == 2);
  lock.unlock();
  for (auto& t : workers) t.join();
  assert(done == 4);

  // Two backlogged queues. Earlier completions must not wake the reader.
  // Once the first queue reaches its target, the other one must still block.
  idroid::SurfaceWrites::Targets targets;
  for (uint64_t seq = 1; seq <= 8; ++seq) {
    targets.add({1, seq});
    targets.add({2, 9 - seq});
  }
  uint64_t completed[3] = {};
  uint64_t asleep_on = 0;
  lock.lock();
  std::thread blocked([&] {
    std::unique_lock<std::mutex> guard(mutex);
    const auto end = steady_clock::now() + seconds(5);
    auto runs = [&](uint64_t queue, uint64_t through) { return completed[queue] < through; };
    while (auto pending = targets.pending(runs)) {
      assert(steady_clock::now() < end);
      asleep_on = pending->first;
      changed.notify_one();
      waiting.wait_until(guard, pending->first, pending->second, end);
    }
    asleep_on = 3;
    changed.notify_one();
  });
  for (uint64_t queue : {1u, 2u}) {
    assert(changed.wait_for(lock, seconds(5), [&] { return asleep_on == queue; }));
    for (uint64_t seq = 1; seq <= 8; ++seq) {
      completed[queue] = seq;
      assert(waiting.completed(queue, seq) == (seq == 8 ? 1u : 0u));
    }
  }
  lock.unlock();
  blocked.join();
  assert(asleep_on == 3);
}
