// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace idroid {

// Snapshot a validated record before publishing the consumer offset. A copy
// notice only needs its header. Padding can be shorter than that header.
// For a plain completion leave bytes empty until its owner is known.
template <class Header, class Complete>
bool snapshot_control_reply(Header& h, const uint8_t* record, uint32_t pad, uint32_t notice,
                           uint32_t completion, Complete& plain, std::vector<uint8_t>& bytes) {
  bytes.clear();
  if (h.type == pad || h.size < sizeof h) return true;
  if (h.type == notice) {
    std::memcpy(&h.seqno, record + offsetof(Header, seqno), sizeof h.seqno);
    return true;
  }
  if (h.type == completion && h.size == sizeof plain) {
    std::memcpy(&plain, record, sizeof plain);
    h = plain.header;
    if (h.size != sizeof plain) return false;
    if (h.type == completion) return true;
    // If the type changed, route the private snapshot through the usual batch.
    record = reinterpret_cast<const uint8_t*>(&plain);
  }
  // Route by the private reply, not a separate read of the shared slot.
  // Its length must still agree with the validated extent before advancing.
  bytes.assign(record, record + h.size);
  std::memcpy(&h, bytes.data(), sizeof h);
  return h.size == bytes.size();
}

// Borrow the connection's receive packet or the caller's wire struct only
// during post(). No source pointer is retained by the ring or reply waiter.
struct ControlMessage {
  const uint8_t* data;
  size_t size;

  template <class Header>
  bool valid(size_t maximum) const {
    return data && size >= sizeof(Header) && size <= maximum && size % 8 == 0;
  }

  // The caller has checked the size and reserved a contiguous slot after any wrap padding.
  // Only stamp the copy owned by the ring. The source may be unaligned and
  // dispatch still needs it for tracing or caching after the answer arrives.
  template <class Header>
  uint32_t write_to(uint8_t* slot, uint64_t seqno) const {
    Header h;
    std::memcpy(&h, data, sizeof h);
    h.size = static_cast<uint32_t>(size);
    h.seqno = seqno;
    std::memcpy(slot, &h, sizeof h);
    std::memcpy(slot + sizeof h, data + sizeof h, size - sizeof h);
    return h.type;
  }
};

template <typename T>
ControlMessage bytes_of(const T& message) {
  static_assert(std::is_trivially_copyable_v<T>);
  return {reinterpret_cast<const uint8_t*>(&message), sizeof message};
}

}  // namespace idroid
