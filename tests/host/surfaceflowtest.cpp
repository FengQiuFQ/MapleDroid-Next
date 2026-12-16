// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gpu/host/surface_flow.hpp"

#include <cstdio>
#include <vector>

// Parser seams, not a copy of the GPU ABI. The host instantiates the same parser
// with reims_graphics_wire.h; these deliberately small layouts exercise its bounds.
struct Wire {
  struct Header { uint32_t type, size; uint64_t seqno; };
  struct Command { Header header; uint64_t queue_obj_id, op_bytes; };
  struct Op { uint32_t tag, len; };
  struct Use { uint64_t block_offset, cpu_gen; uint32_t flags, reserved; };
  struct Wait { uint64_t queue_obj_id, seqno; };
  enum { kCommand = 1, kUse = 2, kSurface = 3, kCommit = 4 };
};
using Record = std::vector<uint8_t>;
static int failures;
static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}
template <typename T>
static void append(Record& r, uint32_t tag, const T& body) {
  const auto start = r.size();
  const Wire::Op op{tag, sizeof(Wire::Op) + sizeof(T)};
  r.resize(start + op.len);
  memcpy(r.data() + start, &op, sizeof op);
  memcpy(r.data() + start + sizeof op, &body, sizeof body);
}
static void seal(Record& r) {
  const Wire::Command cb{{Wire::kCommand, static_cast<uint32_t>(r.size()), 30},
                         101, r.size() - sizeof(Wire::Command)};
  memcpy(r.data(), &cb, sizeof cb);
}
int main() {
  SurfaceFlow<Wire> flow;
  constexpr uint64_t offset = 123456789;
  flow.live(offset, 10);
  Record r(sizeof(Wire::Command));
  append(r, Wire::kCommit, Wire::Wait{104, 22});
  append(r, Wire::kSurface, Wire::Wait{102, 9});
  append(r, Wire::kUse, Wire::Use{offset, 8, 0, 0});
  seal(r);
  const auto read = [&](const Record& bytes) {
    return flow.scan(bytes.data(), bytes.size(), 101, 30, flow.epoch());
  };
  check(read(r) == "3 c104:22 s102:9 u10:8:0", "distinct order types and numeric declarations");
  check(read(r).find(std::to_string(offset)) == std::string::npos, "no block address in output");
  bool short_ok = true;
  for (size_t len = 0; len < r.size(); ++len)
    short_ok &= flow.scan(r.data(), len, 101, 30, flow.epoch()) == "?";
  check(short_ok, "all record truncations remain unknown");
  check(flow.scan(r.data(), r.size(), 102, 30, flow.epoch()) == "?", "wrong queue rejected");
  check(flow.scan(r.data(), r.size(), 101, 29, flow.epoch()) == "?", "wrong sequence rejected");
  const auto before = flow.epoch();
  flow.live(offset, 0);
  check(read(r) == "?", "retired block remains unknown");
  flow.live(offset, 11);
  check(flow.scan(r.data(), r.size(), 101, 30, before) == "?", "reuse during snapshot rejected");
  check(read(r) == "3 c104:22 s102:9 u11:8:0", "new serial after address reuse");
  auto broken = r;
  memset(broken.data() + sizeof(Wire::Command), 0, sizeof(Wire::Op));
  check(read(broken) == "?", "zero op length rejected");
  broken = r;
  append(broken, Wire::kSurface, Wire::Wait{103, 1});
  seal(broken);
  check(read(broken) == "?", "duplicate ordering declaration rejected");
  broken = r;
  append(broken, Wire::kUse, uint64_t{0});
  seal(broken);
  check(read(broken) == "?", "short use body rejected");
  broken = r;
  for (int i = 0; i < 30; ++i) append(broken, Wire::kUse, Wire::Use{offset, 8, 0, 0});
  seal(broken);
  check(read(broken) == "?", "more than 32 declarations rejected");
  broken.resize(SurfaceFlow<Wire>::kMaxBytes + 8);
  seal(broken);
  check(read(broken) == "?", "oversize snapshot rejected");
  return failures ? 1 : 0;
}
