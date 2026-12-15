// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gpu/host/control_room.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono;
constexpr uint64_t kData = 32768;

// Exercise the predicate on either side of the wait without wall-clock assertions.
struct Interrupts {
  unsigned waits = 0;
  uint64_t elapsed_us = 0;
  uint64_t* during_wait = nullptr;

  template <class Room>
  bool wait_for(std::unique_lock<std::mutex>& hold, microseconds limit, Room room) {
    assert(hold.owns_lock());
    if (room()) return true;
    ++waits;
    assert(!room());  // unrelated interrupt
    assert(limit.count() == (waits <= 100 ? 50 : 1000));
    if (during_wait) {
      *during_wait += 8;
      assert(!room());  // partial progress
      *during_wait += 8;
      return room();
    }
    elapsed_us += limit.count();
    return room();
  }
};

void test() {
  std::mutex irq;
  Interrupts irq_during_wait;
  uint64_t during = 0;
  irq_during_wait.during_wait = &during;
  unsigned rings = 0;
  idroid::wait_for_control_room(irq, irq_during_wait, kData, kData, 16,
                                [&] { return during; }, [&] { ++rings; });
  assert(rings == 1 && irq_during_wait.waits == 1 && !irq_during_wait.elapsed_us);

  // The final eight bytes before wrap are padding. The producer count itself
  // may also roll over. Equal room is sufficient; message bytes alone are not.
  for (uint64_t produced : {kData * 2 - 8, uint64_t{UINT64_MAX} - 7, uint64_t{8}}) {
    for (unsigned early : {0u, 1u, 2u, 100u, 101u, 102u}) {
      Interrupts changed;
      uint64_t taken = produced - kData + (early ? 32 : 40);
      auto consumer = [&] { return taken; };
      unsigned kicks = 0;
      auto kick = [&] {
        // An inline doorbell callback takes the same lock as Host::raise().
        std::lock_guard<std::mutex> hold(irq);
        assert(kicks < early);
        if (++kicks == early) taken += 8;
      };
      idroid::wait_for_control_room(irq, changed, kData, produced, 40, consumer, kick);
      assert(kicks == early && changed.waits == (early ? early - 1 : 0));
      if (early == 102) assert(changed.elapsed_us == 6000);
      assert(kData - (produced - taken) == 40);
    }
  }
}

// Each synthetic doorbell asks a worker to take one 64-byte record. It can
// interrupt before or during the wait. Only the consumer count authorizes a
// write. Repeated doorbells for the same target are harmless.
double run(bool polling, unsigned count, bool signal = true) {
  std::mutex irq, device;
  std::condition_variable changed, posted;
  std::atomic<uint64_t> taken{0};
  unsigned target = 0, raised = 0;
  std::thread worker([&] {
    for (unsigned i = 1; i <= count; ++i) {
      std::unique_lock<std::mutex> hold(device);
      posted.wait(hold, [&] { return target >= i; });
      hold.unlock();
      taken.store(i * 64);
      if (signal) {
        std::lock_guard<std::mutex> entered(irq);
        ++raised;
        changed.notify_all();
      }
    }
  });
  // A service waiter shares the interrupt. Posting must not consume its signal.
  std::thread service([&] {
    if (!signal) return;
    std::unique_lock<std::mutex> hold(irq);
    changed.wait(hold, [&] { return raised == count; });
  });
  auto start = steady_clock::now();
  for (unsigned i = 1; i <= count; ++i) {
    const uint64_t produced = kData + (i - 1) * 64;
    auto consumer = [&] { return taken.load(); };
    auto kick = [&] {
      std::lock_guard<std::mutex> hold(device);
      target = i;
      posted.notify_one();
    };
    if (polling) {
      // Original post/post_run backoff at 9d8a3f3.
      for (unsigned n = 0; kData - (produced - consumer()) < 64; ++n) {
        kick();
        std::this_thread::sleep_for(microseconds(n < 100 ? 50 : 1000));
      }
    } else {
      idroid::wait_for_control_room(irq, changed, kData, produced, 64, consumer, kick);
    }
    assert(consumer() == i * 64);
  }
  auto elapsed = steady_clock::now() - start;
  worker.join();
  service.join();
  return duration<double, std::micro>(elapsed).count() / count;
}

void bench(bool signal) {
  constexpr unsigned count = 256;
  std::vector<double> a, b;
  for (unsigned round = 0; round < 3; ++round) {
    a.push_back(run(true, count, signal));
    b.push_back(run(false, count, signal));
    b.push_back(run(false, count, signal));
    a.push_back(run(true, count, signal));
  }
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  std::printf("%u full posts, IRQ %s, median / slowest batch mean (us/post): %.2f / %.2f -> %.2f / %.2f\n",
              count, signal ? "on" : "off", (a[2] + a[3]) / 2, a.back(), (b[2] + b[3]) / 2, b.back());
}

}  // namespace

int main(int argc, char** argv) {
  test();
  run(false, 256);
  run(false, 32, false);
  if (argc == 2 && !std::strcmp(argv[1], "--bench")) {
    bench(true);
    bench(false);
  }
}
