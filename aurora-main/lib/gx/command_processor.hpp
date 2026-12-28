#pragma once

#include "dolphin/gx/GXEnum.h"
#include "../internal.hpp"

#include <cstdint>
#include <vector>

namespace aurora::gx::fifo {

// Reset the CP write-deduplication state whenever the GX shadow state is reinitialized.
void reset_cp_register_cache();

// Process a buffer of GX FIFO commands
void process(const uint8_t* data, uint32_t size, bool bigEndian);

// Submit already-packed direct vertex bytes against the current GX state.
bool submit_raw_draw(GXPrimitive prim, GXVtxFmt fmt, const uint8_t* vertices, uint16_t vtxCount,
                     uint32_t vertexBytes);

// A display list of nothing but triangles in one vertex format, unpacked once: all corners in a row, and the triangles
// between them. Drawing it is two copies, however many strips it had.
struct PreparedList {
  std::vector<uint8_t> vertices;
  std::vector<uint16_t> indices;
  uint32_t vtxCount = 0;
  uint32_t vtxSize = 0;
  GXPrimitive prim{};
  GXVtxFmt fmt{};
};
// The vertex layout of the list must be in effect for both; false: use process instead.
bool prepare_list(const uint8_t* data, uint32_t size, PreparedList& out);
bool submit_prepared_list(const PreparedList& list);

} // namespace aurora::gx::fifo
