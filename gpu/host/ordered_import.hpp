// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstring>
#include "RgfxImportOrder.hpp"

namespace idroid {

// The optional suffix is between the bundle and gpu-host only. The device
// still receives an ordinary texture create with its original surface facts.
inline RgfxImportOrder take_import_order(const uint8_t* bytes, uint64_t& size) {
  RgfxImportOrder order{};
  if (size != kRgfxImportBytes + sizeof order) return {};
  std::memcpy(&order, bytes + kRgfxImportBytes, sizeof order);
  if (order.magic != kRgfxImportMagic) return {};
  size = kRgfxImportBytes;
  RgfxSurfaceFacts facts{};
  RgfxTextureFromIOSurface view{};
  std::memcpy(&view, bytes, sizeof view);
  std::memcpy(&facts, bytes + RGFX_SURFACE_FACTS_OFFSET, sizeof facts);
  // Restrict the experiment to single-plane colour views in the shared cache.
  if (view.desc.usage != 1 || view.plane || view.writers_offset != 32 || facts.plane_count ||
      (facts.surface_pixel_format != 0x42475241 && facts.surface_pixel_format != 0x52474241 &&
       facts.surface_pixel_format != 0x52476841))
    return {};
  return order;
}

inline bool import_order_supported(uint64_t taken, bool in_place) {
  constexpr uint64_t need = RGFX_FEATURE_SURFACE_ORDER | RGFX_FEATURE_COMMIT_ORDER;
  return in_place && (taken & need) == need;
}

// An import that widens the current Vulkan image can need an idle cache.
// Observe every view of the block while the option is enabled. Only a
// full-size, single-shape family with a readable render target qualifies.
// Invalidate for the rest of this block lifetime on any ambiguity.
struct ImportShape {
  uint64_t stride = 0;
  uint32_t format = 0, width = 0, height = 0;
  uint64_t target_context = 0;
  bool excluded = false;

  void observe(const RgfxTextureFromIOSurface& view, const uint8_t* bytes, uint64_t size) {
    if (excluded) return;
    const auto& d = view.desc;
    if (size != kRgfxImportBytes || view.plane || view.offset || view.writers_offset != 32 ||
        !view.bytes_per_row || !d.pixel_format || d.texture_type != 2 || !d.width || !d.height ||
        d.mipmap_level_count != 1 || d.sample_count != 1 || d.depth != 1 || d.array_length != 1 ||
        (d.usage != 1 && d.usage != 5)) {
      excluded = true;
      return;
    }
    RgfxSurfaceFacts facts{};
    std::memcpy(&facts, bytes + RGFX_SURFACE_FACTS_OFFSET, sizeof facts);
    if (facts.plane_count || facts.width != d.width || facts.height != d.height ||
        (stride && (stride != view.bytes_per_row || format != d.pixel_format ||
                    width != d.width || height != d.height))) {
      excluded = true;
      return;
    }
    stride = view.bytes_per_row;
    format = d.pixel_format;
    width = d.width;
    height = d.height;
    if (d.usage == 5) {  // ShaderRead | RenderTarget
      const uint64_t owner = view.obj_id >> RGFX_CONTEXT_OBJ_ID_SHIFT;
      if (!owner || (target_context && target_context != owner)) excluded = true;
      target_context = owner;
    }
  }
};

// Under surface_lock_. Only an exact snapshot of the highest write on
// the sole foreign queue may replace the host wait. A newer post, a stale
// block, an active CPU transfer or an old bundle keeps the original path.
template <class Block>
bool import_covers(const Block& b, uint64_t client, uint64_t context, const RgfxImportOrder& order) {
  if (!b.shape.target_context || b.shape.excluded || order.magic != kRgfxImportMagic ||
      b.shape.target_context != (order.writer.queue_obj_id >> RGFX_CONTEXT_OBJ_ID_SHIFT) ||
      b.offset != order.block || !order.serial ||
      b.serial != order.serial || b.making || b.releasing || b.syncing || b.cpu_gen ||
      !b.holds.count(client) || !order.writer.queue_obj_id || !order.writer.seqno)
    return false;
  uint64_t last = 0;
  for (const auto& w : b.writes) {
    if ((w.first >> RGFX_CONTEXT_OBJ_ID_SHIFT) == context) continue;
    if (w.first != order.writer.queue_obj_id) return false;
    if (w.second > last) last = w.second;
  }
  return last == order.writer.seqno;
}

}  // namespace idroid
