#pragma once

#include "gx.hpp"

namespace aurora::gx {
ShaderInfo build_shader_info(const ShaderConfig& config) noexcept;
Light prepare_shader_light(Light light) noexcept;
gfx::Range build_uniform(const ShaderInfo& info, uint32_t vtxStart, const BindGroupRanges& ranges,
                         const std::array<u32, 2>& attrScales, const u32* generalSetup) noexcept;
u8 color_channel(GXChannelID id) noexcept;
}; // namespace aurora::gx
