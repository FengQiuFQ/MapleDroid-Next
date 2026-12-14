// SPDX-License-Identifier: GPL-3.0-or-later

// Check control reply cancellation and compare slot contents against the staging
// path at 6e480a2. Run with --bench for ABBA batches, excluding ring waits and GPU time.
#include "../../gpu/host/control_message.hpp"
#include "../../gpu/host/control_wait.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {

using idroid::ControlMessage;
using idroid::bytes_of;

// Production instantiates write_to with reims_graphics_wire.h's RgfxMsgHeader.
struct Header {
  uint32_t type, size;
  uint64_t seqno;
};
constexpr size_t kMax = 16384;  // half RGFX_CONTROL_RING_DATA_SIZE

void check(bool ok) {
  if (!ok) std::abort();
}

__attribute__((noinline)) uint32_t staged(ControlMessage src, uint8_t* slot, uint64_t seqno) {
  std::vector<uint8_t> message(src.data, src.data + src.size);
  Header h;
  std::memcpy(&h, message.data(), sizeof h);
  h.size = static_cast<uint32_t>(message.size());
  h.seqno = seqno;
  std::memcpy(message.data(), &h, sizeof h);
  std::memcpy(slot, message.data(), message.size());
  return h.type;
}

__attribute__((noinline)) uint32_t direct(ControlMessage src, uint8_t* slot, uint64_t seqno) {
  check(src.valid<Header>(kMax));
  return src.write_to<Header>(slot, seqno);
}

void test() {
  std::vector<uint8_t> packet(kMax + 8);
  std::mt19937 rng(0x8800);
  for (auto& b : packet) b = static_cast<uint8_t>(rng());
  const auto saved = packet;
  check(!ControlMessage{nullptr, 24}.valid<Header>(kMax));
  for (size_t n : {0u, 8u, 15u, 17u, 16385u, 16392u})
    check(!ControlMessage{packet.data(), n}.valid<Header>(kMax));

  std::vector<uint8_t> before(kMax + 16), after(kMax + 16);
  for (size_t n = sizeof(Header); n <= kMax; n += 8) {
    // Alternate unaligned receive data and preserve guards around the slot.
    const ControlMessage message{packet.data() + (n / 8) % 8, n};
    uint64_t seqno = (uint64_t{rng()} << 32) | rng();
    std::fill(before.begin(), before.end(), 0x55);
    std::fill(after.begin(), after.end(), 0x55);
    check(staged(message, before.data() + 8, seqno) == direct(message, after.data() + 8, seqno));
    check(before == after && packet == saved);
  }
  // A stack message may omit its optional tail. Temporaries live through the
  // enclosing call, and reusing the receive packet cannot change ring bytes.
  struct Extended {
    Header header;
    uint64_t object, generation;
  } stack{{42, 0, 13}, 77, 23};
  auto prefix = bytes_of(stack);
  prefix.size -= sizeof(uint64_t);
  check(direct(prefix, after.data(), UINT64_MAX) == 42);
  staged(prefix, before.data(), UINT64_MAX);
  check(before == after && stack.header.size == 0 && stack.header.seqno == 13);
  check(direct(bytes_of(Extended{stack}), after.data(), 0) == 42);
  staged(bytes_of(stack), before.data(), 0);
  stack.object = 0;
  check(before == after);
  puts("GPU control messages: type, size, sequence, payload, source and guards match");
}

void test_submit_close() {
  std::mutex mutex;
  std::condition_variable changed;
  std::atomic<bool> closed{false};
  bool done = false;
  unsigned polls = 0;
  std::unique_lock<std::mutex> hold(mutex);
  auto gone = [&] {
    check(!hold.owns_lock());
    ++polls;
    return true;
  };

  // Detach has notified after registration, before the submitter starts waiting.
  closed = true;
  changed.notify_one();
  check(!idroid::wait_for_control_reply(hold, changed, done, &closed, gone));
  check(hold.owns_lock() && polls == 0);

  // An answer delivered before the submitter reacquires the lock wins over close.
  done = true;
  check(idroid::wait_for_control_reply(hold, changed, done, &closed, gone));
  check(hold.owns_lock() && polls == 0);
  puts("GPU control replies: close before wait skips polling; delivered answer wins");
}

template <typename Write>
double bench(Write write, size_t size) {
  std::vector<uint8_t> src(size, 0x88), dst(size);
  constexpr unsigned kIterations = 100000;
  const auto start = std::chrono::steady_clock::now();
  for (unsigned i = 1; i <= kIterations; ++i) write({src.data(), size}, dst.data(), i);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  Header h;
  std::memcpy(&h, dst.data(), sizeof h);
  check(h.size == size && h.seqno == kIterations && dst.back() == 0x88);
  return std::chrono::duration<double, std::nano>(elapsed).count() / kIterations;
}

}  // namespace

int main(int argc, char** argv) {
  test();
  test_submit_close();
  if (argc != 2 || std::strcmp(argv[1], "--bench")) return 0;
  puts("size,staged_ns,direct_ns");
  for (size_t size : {24u, 48u, 128u, 512u, 4096u, 16384u}) {
    for (unsigned trial = 0; trial < 6; ++trial) {
      double a, b;
      if (trial % 2 == 0) {
        a = bench(staged, size);
        b = bench(direct, size);
      } else {
        b = bench(direct, size);
        a = bench(staged, size);
      }
      printf("%zu,%.2f,%.2f\n", size, a, b);
    }
  }
}
