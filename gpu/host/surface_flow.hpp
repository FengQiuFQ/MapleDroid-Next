// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

// Opt-in diagnostics, never an ordering decision. The wire adapter uses the runtime's
// public types; tests supply small records without fetching or building the GPU library.
template <class Wire>
class SurfaceFlow {
 public:
  static constexpr size_t kMaxBytes = 256u << 10;

  void live(uint64_t offset, uint64_t serial) {
    std::lock_guard<std::mutex> hold(lock_);
    if (serial) serials_[offset] = serial;
    else serials_.erase(offset);
    ++epoch_;
  }

  uint64_t epoch() {
    std::lock_guard<std::mutex> hold(lock_);
    return epoch_;
  }

  // `data` is a private snapshot. If a block changed while it was copied, do not
  // attach the snapshot to the new block. A stable mapping still proves declarations
  // only, not texture aliases, actual sampling or the GPU's execution order.
  std::string scan(const uint8_t* data, size_t len, uint64_t queue, uint64_t seq,
                   uint64_t epoch) {
    using Command = typename Wire::Command;
    using Op = typename Wire::Op;
    using Use = typename Wire::Use;
    using Wait = typename Wire::Wait;
    if (len < sizeof(Command) || len > kMaxBytes) return "?";
    Command cb;
    memcpy(&cb, data, sizeof cb);
    if (cb.header.type != Wire::kCommand || cb.header.size != len || cb.header.seqno != seq ||
        cb.queue_obj_id != queue || cb.op_bytes != len - sizeof cb) return "?";
    std::lock_guard<std::mutex> hold(lock_);
    if (epoch != epoch_) return "?";
    std::string fields;
    bool surface = false, commit = false;
    size_t count = 0;
    for (size_t o = sizeof cb; o < len;) {
      Op op;
      if (len - o < sizeof op) return "?";
      memcpy(&op, data + o, sizeof op);
      if (op.len < sizeof op || op.len % 8 || op.len > len - o) return "?";
      const auto* body = data + o + sizeof op;
      const size_t size = op.len - sizeof op;
      if (op.tag == Wire::kUse) {
        Use u;
        if (size != sizeof u || ++count > 32) return "?";
        memcpy(&u, body, sizeof u);
        auto found = serials_.find(u.block_offset);
        if (found == serials_.end()) return "?";
        fields += " u" + std::to_string(found->second) + ":" + std::to_string(u.cpu_gen) +
                  ":" + std::to_string(u.flags);
      } else if (op.tag == Wire::kSurface || op.tag == Wire::kCommit) {
        const bool is_surface = op.tag == Wire::kSurface;
        bool& seen = is_surface ? surface : commit;
        Wait w;
        if (seen || size % sizeof w) return "?";
        seen = true;
        for (size_t i = 0; i < size; i += sizeof w) {
          if (++count > 32) return "?";
          memcpy(&w, body + i, sizeof w);
          fields += (is_surface ? " s" : " c") + std::to_string(w.queue_obj_id) + ":" +
                    std::to_string(w.seqno);
        }
      }
      o += op.len;
    }
    return std::to_string(surface + 2 * commit) + fields;
  }

 private:
  // Leaf lock: callers can hold the service or surface lock. Never log or call
  // back into the host while holding this one.
  std::mutex lock_;
  std::unordered_map<uint64_t, uint64_t> serials_;
  uint64_t epoch_ = 0;
};
