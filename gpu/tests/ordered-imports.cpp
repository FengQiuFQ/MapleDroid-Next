// SPDX-License-Identifier: GPL-3.0-or-later
// Run after scripts/gpu-sources.sh reims-vgpu (see gpu/README.md).
#include "../host/ordered_import.hpp"
#include "../host/control_message.hpp"
#include "../host/surface_writes.hpp"
#include <cassert>
#include <cstdio>

using namespace idroid;

struct Block {
  uint64_t offset = 4096, serial = 17, cpu_gen = 0;
  bool making = false, releasing = false, syncing = false;
  std::map<uint64_t, int> holds{{1, 1}, {2, 1}};
  SurfaceWrites::List writes;
  ImportShape shape;
};

struct Packet {
  RgfxTextureFromIOSurface texture;
  RgfxSurfaceFacts facts;
  RgfxImportOrder proof;

  const uint8_t* bytes() const { return reinterpret_cast<const uint8_t*>(this); }
};
static_assert(offsetof(Packet, proof) == kRgfxImportBytes);

int main() {
  constexpr uint64_t both = RGFX_FEATURE_SURFACE_ORDER | RGFX_FEATURE_COMMIT_ORDER;
  assert(import_order_supported(both, true));
  assert(!import_order_supported(both, false));
  assert(!import_order_supported(RGFX_FEATURE_SURFACE_ORDER, true));
  assert(!import_order_supported(RGFX_FEATURE_COMMIT_ORDER, true));
  constexpr uint64_t a = (1ull << RGFX_CONTEXT_OBJ_ID_SHIFT) | 5, b = a + 1;
  RgfxSurfaceWriters slots{};
  RgfxImportPin pin;
  Block live;
  live.writes = {{a, 1}, {a, 72}, {a, 3}};
  assert(!pin.capture(slots, live.offset, live.serial).magic);
  slots.writers[0] = {a, 72};
  slots.writers[3] = {b, 9};
  assert(!pin.capture(slots, live.offset, live.serial).magic);
  slots.writers[3] = {};
  Packet p{};
  p.proof = pin.capture(slots, live.offset, live.serial);
  auto& view = p.texture;
  view.header.type = RGFX_CMD_TEXTURE_FROM_IOSURFACE;
  view.header.size = sizeof p;
  view.bytes_per_row = 4736;
  view.writers_offset = 32;
  p.facts.surface_pixel_format = 0x42475241;
  auto& d = view.desc;
  d.width = p.facts.width = 1170;
  d.height = p.facts.height = 2532;
  d.texture_type = 2;
  d.pixel_format = 80;
  d.mipmap_level_count = d.sample_count = d.depth = d.array_length = 1;
  view.obj_id = a + 7;
  d.usage = 5;
  live.shape.observe(view, p.bytes(), kRgfxImportBytes);
  view.obj_id = (2ull << RGFX_CONTEXT_OBJ_ID_SHIFT) | 12;
  d.usage = 1;
  uint64_t size = sizeof p;
  const auto proof = take_import_order(p.bytes(), size);
  assert(size == kRgfxImportBytes);
  live.shape.observe(view, p.bytes(), size);
  auto ok = [&](const Block& block) { return import_covers(block, 2, 2, proof); };
  assert(ok(live));
  // Never expose the private proof on the device ring.
  uint8_t ring[sizeof p] = {};
  ControlMessage msg{p.bytes(), size};
  msg.write_to<RgfxMsgHeader>(ring, 123);
  RgfxMsgHeader h;
  std::memcpy(&h, ring, sizeof h);
  assert(h.size == kRgfxImportBytes && h.seqno == 123 && ring[h.size] == 0);
  assert(!take_import_order(p.bytes(), size).magic);
  size = sizeof p - 1;
  assert(!take_import_order(p.bytes(), size).magic);
  p.facts.plane_count = 2;
  size = sizeof p;
  assert(!take_import_order(p.bytes(), size).magic && size == kRgfxImportBytes);
  p.facts.plane_count = 0;
  assert(!import_covers(live, 3, 2, proof));
  assert(!import_covers(live, 2, 1, proof));
  assert(!import_covers(live, 2, 2, {}));
  auto reject = [&](auto mutate) {
    auto bad = live;
    mutate(bad);
    assert(!ok(bad));
  };
  reject([](Block& x) { ++x.serial; });
  reject([](Block& x) { ++x.offset; });
  reject([](Block& x) { ++x.cpu_gen; });
  reject([](Block& x) { x.making = true; });
  reject([](Block& x) { x.syncing = true; });
  reject([](Block& x) { x.releasing = true; });
  reject([&](Block& x) { x.writes.emplace_back(b, 1); });
  reject([&](Block& x) { x.writes.emplace_back(a, 73); });
  reject([](Block& x) { x.writes.clear(); });
  reject([](Block& x) { x.shape = {}; });
  reject([](Block& x) { x.shape.target_context = 4; });
  for (int i = 0; i < 7; ++i) {
    Packet other = p;
    if (i == 0) ++other.texture.bytes_per_row;
    if (i == 1) ++other.texture.desc.pixel_format;
    if (i == 2) ++other.texture.offset;
    if (i == 3) other.texture.desc.usage = 4;
    if (i == 4) ++other.texture.desc.width;
    if (i == 5) ++other.texture.desc.sample_count;
    if (i == 6) ++other.facts.plane_count;
    reject([&](Block& x) {
      x.shape.observe(other.texture, other.bytes(), size);
      x.shape.observe(view, p.bytes(), size);
    });
  }
  // Stop after each of the three release stores in RgfxSurfaceShadow::give.
  auto held = [&] {
    auto dep = pin.dependency(slots);
    assert(dep.queue_obj_id == a && dep.seqno == 72);
  };
  held();
  slots.writers[0].seqno = 0;
  held();
  slots.writers[0].queue_obj_id = b;
  held();
  slots.writers[0].seqno = 145;
  assert(!pin.capture(slots, 4096, 17).magic);
  assert(pin.dependency(slots).queue_obj_id == b && pin.dependency(slots).seqno == 145);
  slots.writers[0].seqno = 0;
  assert(pin.dependency(slots).queue_obj_id == b && pin.dependency(slots).seqno == 145);
  slots.writers[0] = {};
  assert(!pin.dependency(slots).seqno);
  slots.writers[0] = {a, 1};
  assert(!pin.dependency(slots).seqno);
  assert(pin.capture(slots, 4096, 18).writer.seqno == 1);
  puts("ordered imports: OK");
}
