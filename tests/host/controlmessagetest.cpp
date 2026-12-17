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

void test_control_snapshot() {
  constexpr uint32_t pad = 1, notice = 2, answer = 3, complete = 5;
  struct Complete {
    Header header;
    uint32_t status, detail;
  } plain;
  std::vector<uint8_t> bytes, output;
  uint8_t ring[32769];
  for (uint32_t n : {8u, 16u, 24u, 32u, 128u, 136u, 16384u, 32768u}) {
    for (uint32_t kind : {answer, notice, pad}) {
      auto* slot = ring + sizeof ring - n;
      std::fill_n(slot, n, 0x96);
      Header sent{kind, n, 0x1020304050607080ULL + n};
      std::memcpy(slot, &sent, std::min<size_t>(n, sizeof sent));
      const std::vector<uint8_t> before(slot, slot + n);
      Header h{kind, n, 0};
      check(idroid::snapshot_control_reply(h, slot, pad, notice, complete, plain, bytes));
      // The producer can reuse the entire slot as soon as the consumer advances.
      std::fill_n(slot, n, 0x77);
      if (kind != pad && n >= sizeof h) check(h.seqno == sent.seqno);
      if (kind == answer && n >= sizeof h) {
        check(bytes == before);
      } else {
        check(bytes.empty());
      }
    }
  }

  // The prefix used to bound the slot is not the reply used for routing.
  // Model a different same-size answer at copy time without racing threads.
  {
    Header prefix{answer, 24, 0}, sent{answer + 1, 24, 47};
    uint8_t slot[24] = {};
    std::memcpy(slot, &sent, sizeof sent);
    check(idroid::snapshot_control_reply(prefix, slot, pad, notice, complete, plain, bytes));
    check(bytes.size() == sizeof slot);
    Header delivered;
    std::memcpy(&delivered, bytes.data(), sizeof delivered);
    check(prefix.type == delivered.type && prefix.seqno == delivered.seqno);
    // A new length must not change the validated consumer advance.
    for (uint32_t size : {16u, 32u}) {
      prefix = {answer, 24, 0};
      sent.size = size;
      std::memcpy(slot, &sent, sizeof sent);
      check(!idroid::snapshot_control_reply(prefix, slot, pad, notice, complete, plain, bytes));
    }
  }

  // A plain COMPLETE survives immediate ring reuse without growing a cold batch slot.
  {
    std::vector<uint8_t> cold;
    Complete sent{{complete, sizeof sent, 47}, 23, 81};
    uint8_t slot[33] = {};
    Header h{complete, sizeof sent, 0};
    std::memcpy(slot + 1, &sent, sizeof sent);
    check(idroid::snapshot_control_reply(h, slot + 1, pad, notice, complete, plain, cold));
    std::fill_n(slot, sizeof slot, 0);
    check(cold.empty() && cold.capacity() == 0 && h.seqno == 47);
    check(std::memcmp(&plain, &sent, sizeof sent) == 0);

    // Extended addresses stay whole. A changed prefix must never route a stale completion.
    for (uint32_t kind : {complete, answer}) {
      sent.header = {kind, kind == complete ? 32u : 24u, 73};
      std::memcpy(slot, &sent, sizeof sent);
      slot[31] = 0xbe;
      h = {complete, sent.header.size, 0};
      check(idroid::snapshot_control_reply(h, slot, pad, notice, complete, plain, cold));
      check(h.type == kind && h.seqno == 73 && cold.size() == sent.header.size);
      check(std::memcmp(cold.data(), slot, cold.size()) == 0);
    }
    sent.header = {complete, 32, 88};
    std::memcpy(slot, &sent, sizeof sent);
    h = {complete, 24, 0};
    check(!idroid::snapshot_control_reply(h, slot, pad, notice, complete, plain, cold));
  }

  // Alternate two short replies. Once both buffers exist each dispatch can
  // recycle the client's empty output without aliasing the prior reply.
  bytes = std::vector<uint8_t>();
  for (uint64_t seq = 0; seq < 256; ++seq) {
    Header sent{answer, 32, seq}, h{answer, 32, 0};
    uint8_t slot[32] = {};
    std::memcpy(slot, &sent, sizeof sent);
    slot[31] = static_cast<uint8_t>(seq);
    output.clear();
    std::vector<uint8_t> pending;
    pending.swap(output);
    auto* previous = bytes.data();
    check(idroid::snapshot_control_reply(h, slot, pad, notice, complete, plain, bytes));
    if (seq >= 2) check(bytes.data() == previous);
    pending.swap(bytes);
    output = std::move(pending);
    check(bytes.empty() && output.size() == 32 && output.back() == seq && h.seqno == seq);
  }
  puts("GPU control replies: padding, notices, slot reuse and short reply rotation OK");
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
  test_control_snapshot();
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
