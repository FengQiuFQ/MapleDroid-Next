// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gpu/host/queue_waiters.hpp"

#include <cassert>
#include <thread>
#include <vector>

int main() {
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
}
