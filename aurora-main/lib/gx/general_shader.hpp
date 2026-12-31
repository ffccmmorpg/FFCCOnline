#pragma once

#include "pipeline.hpp"
#include "shader_info.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace aurora::gx {
std::string shader_source(const ShaderConfig& config) noexcept;

// The functions every GX shader uses for reading vertices and for TEV arithmetic.
std::string_view shader_maths() noexcept;

// Drops what cannot change the picture, so that equal setups become equal configs.
void simplify_pipeline_config(PipelineConfig& config) noexcept;

using GeneralSetup = std::array<u32, 27 * 4>;

bool is_general_config(const ShaderConfig& config) noexcept;
bool general_shader_covers(const ShaderConfig& config) noexcept;
PipelineConfig general_pipeline_config(const PipelineConfig& config) noexcept;
// Versions of it with less in them that can draw this setup too, the leanest first.
inline constexpr u32 kGeneralVariants = 16;
std::vector<PipelineConfig> lean_general_configs(const PipelineConfig& config) noexcept;
wgpu::ShaderModule build_general_shader(const ShaderConfig& config) noexcept;
GeneralSetup pack_general_setup(const ShaderConfig& config) noexcept;
ShaderInfo general_shader_info(const ShaderInfo& own) noexcept;
std::vector<PipelineConfig> general_pipelines(u32 samples);
} // namespace aurora::gx
