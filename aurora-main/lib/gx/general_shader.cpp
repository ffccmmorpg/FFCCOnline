// One shader that reads the whole GX setup (vertex layout, texture coordinates, lights, TEV stages, fog) as data.
// It is built when the program starts and draws whatever does not have a shader of its own yet, so nothing is
// missing from a picture the first time a combination turns up. It shares its maths with the generated shaders.
#include "../gfx/common.hpp"
#include "../webgpu/gpu.hpp"
#include "general_shader.hpp"

#include <algorithm>

namespace aurora::gx {
namespace {
constexpr u8 kGeneralMark = 0xFF; // as the fog type, which no draw can have

// The same shader with less in it, for the many draws that need less. Kept in the config's vertex stride; 0 is the whole
// shader. A shader that can throw pixels away also makes the GPU test depth late, so that alone is worth a variant.
struct Variant {
  u32 stages = MaxTevStages;
  bool discards = true;
  bool indirect = true;

  bool covers(const Variant& need) const noexcept {
    return stages >= need.stages && (discards || !need.discards) && (indirect || !need.indirect);
  }
};
constexpr std::array<u32, 4> kStageLimits{MaxTevStages, 4, 2, 1};

constexpr Variant variant_of(u32 id) noexcept { return {kStageLimits[id >> 2 & 3], (id & 1) == 0, (id & 2) == 0}; }

Variant needed_variant(const ShaderConfig& config) noexcept {
  const auto setup = pack_general_setup(config);
  Variant need{.stages = config.tevStageCount, .discards = true, .indirect = false};
  const u32 test = setup[102];
  need.discards = (test & 0xFF) != (GX_ALWAYS | GX_ALWAYS << 4) || (test >> 8 & 3) > GX_AOP_OR;
  for (u32 i = 0; i < config.tevStageCount && i < MaxTevStages; ++i) {
    const u32 channel = setup[i * 4 + 1] >> 22 & 7;
    need.indirect = need.indirect || (setup[i * 4 + 3] & 1u << 10) != 0 || channel == 2 || channel == 3;
  }
  return need;
}

PipelineConfig general_config(const PipelineConfig& config, u32 variant) noexcept {
  PipelineConfig general = config;
  general.shaderConfig = {};
  general.shaderConfig.fogType = kGeneralMark;
  general.shaderConfig.vtxStride = static_cast<u8>(variant);
  return general;
}

u32 ind_scale_shift(GXIndTexScale scale) noexcept {
  return std::min<u32>(underlying(scale) - underlying(GX_ITS_1), 8u);
}

u32 swap_bits(const TevSwap& swap) noexcept {
  return underlying(swap.red) | underlying(swap.green) << 2 | underlying(swap.blue) << 4 | underlying(swap.alpha) << 6;
}

u32 op_bits(const TevOp& op) noexcept {
  return underlying(op.op) | underlying(op.bias) << 4 | underlying(op.scale) << 6 | (op.clamp ? 1u << 8 : 0u) |
         underlying(op.outReg) << 9;
}

u32 channel_bits(GXChannelID id) noexcept {
  switch (id) {
  case GX_COLOR0:
  case GX_ALPHA0:
  case GX_COLOR0A0:
    return 0;
  case GX_COLOR1:
  case GX_ALPHA1:
  case GX_COLOR1A1:
    return 1;
  case GX_ALPHA_BUMP:
    return 2;
  case GX_ALPHA_BUMPN:
    return 3;
  default:
    return 4;
  }
}

constexpr std::string_view kGeneralSource = R"""(
struct Light {
    pos: vec3f,
    dir: vec3f,
    color: vec4f,
    cos_att: vec3f,
    dist_att: vec3f,
};
struct Fog {
    color: vec4f,
    a: f32,
    b: f32,
    c: f32,
    pad: f32,
    range_base: vec4f,
    range_k: array<vec4f, 3>,
}
struct Uniform {
    vtx_start: u32,
    current_pnmtx: u32,
    render_viewport_size: vec2f,
    logical_viewport_size: vec2f,
    pad: vec2u,
    array_start: array<u32, 12>,
    line_width: f32,
    line_aspect_y: f32,
    line_tex_offset: f32,
    line_texcoord_mask: u32,
    proj: mat4x4f,
    postex_mtx: array<mat3x4f, 20>,
    nrm_mtx: array<mat3x4f, 10>,
    regs: array<vec4f, 4>,
    lights: array<Light, 8>,
    light_state: vec4u,
    cc: array<vec4f, 8>,
    kcolor: array<vec4f, 4>,
    postmtx: array<mat3x4f, 20>,
    fog: Fog,
    ind_mtx: array<vec4i, 6>,
    texcoord_scale: array<vec4f, 8>,
    tex_size_bias: array<vec4f, 8>,
    gen: array<vec4u, 27>,
};
@group(0) @binding(0)
var<storage, read> vbuf: array<u32>;
@group(0) @binding(1)
var<storage, read> abuf: array<u32>;
@group(1) @binding(0)
var<uniform> ubuf: Uniform;
@group(2) @binding(0) var tex0: texture_2d<f32>;
@group(2) @binding(1) var tex0_samp: sampler;
@group(2) @binding(2) var tex1: texture_2d<f32>;
@group(2) @binding(3) var tex1_samp: sampler;
@group(2) @binding(4) var tex2: texture_2d<f32>;
@group(2) @binding(5) var tex2_samp: sampler;
@group(2) @binding(6) var tex3: texture_2d<f32>;
@group(2) @binding(7) var tex3_samp: sampler;
@group(2) @binding(8) var tex4: texture_2d<f32>;
@group(2) @binding(9) var tex4_samp: sampler;
@group(2) @binding(10) var tex5: texture_2d<f32>;
@group(2) @binding(11) var tex5_samp: sampler;
@group(2) @binding(12) var tex6: texture_2d<f32>;
@group(2) @binding(13) var tex6_samp: sampler;
@group(2) @binding(14) var tex7: texture_2d<f32>;
@group(2) @binding(15) var tex7_samp: sampler;

struct VertexOutput {
    @builtin(position) pos: vec4f,
    @location(0) cc0: vec4f,
    @location(1) cc1: vec4f,
    @location(2) t0: vec3f,
    @location(3) t1: vec3f,
    @location(4) t2: vec3f,
    @location(5) t3: vec3f,
    @location(6) t4: vec3f,
    @location(7) t5: vec3f,
    @location(8) t6: vec3f,
    @location(9) t7: vec3f,
};

// The setup: 0-15 TEV stages, 16-21 vertex attributes, 22-23 texture coordinates, 24 color channels, 25 counts, 26 indirect stages.
fn attr_word(a: u32) -> u32 { return ubuf.gen[16u + (a >> 2u)][a & 3u]; }
fn tcg_word(i: u32) -> u32 { return ubuf.gen[22u + (i >> 2u)][i & 3u]; }

fn read_raw(indexed: bool, off: u32) -> u32 {
  if (indexed) { return load_u32_raw(&abuf, off); }
  return load_u32_raw(&vbuf, off);
}

// Where an attribute of a vertex is; skip: which of several stored indices to use.
fn attr_offset(a: u32, w: u32, vidx: u32, skip: u32) -> u32 {
  let base = ubuf.vtx_start + vidx * (ubuf.gen[25].y & 0xFFu) + ((w >> 9u) & 0xFFu);
  let kind = w & 3u;
  if (kind < 2u) { return base; }
  let stride = (w >> 17u) & 0xFFu;
  if (kind == 2u) { return ubuf.array_start[a - 9u] + (read_raw(false, base + skip) & 0xFFu) * stride; }
  return ubuf.array_start[a - 9u] + bswap16(read_raw(false, base + skip * 2u) & 0xFFFFu, false) * stride;
}

fn comp_size(comp: u32) -> u32 {
  if (comp < 2u) { return 1u; }
  return select(4u, 2u, comp < 4u);
}

fn read_number(indexed: bool, off: u32, comp: u32, frac: u32, le: bool) -> f32 {
  let r = read_raw(indexed, off);
  switch (comp) {
    case 0u: { return f32(r & 0xFFu) / f32(1u << frac); }
    case 1u: { return f32(bitcast<i32>(r << 24u) >> 24u) / f32(1u << frac); }
    case 2u: { return f32(bswap16(r & 0xFFFFu, le)) / f32(1u << frac); }
    case 3u: { return f32(bitcast<i32>(bswap16(r & 0xFFFFu, le) << 16u) >> 16u) / f32(1u << frac); }
    default: { return bitcast<f32>(bswap32(r, le)); }
  }
}

// Up to three numbers of an attribute; group: which third of a nine-number normal.
fn read_vec(a: u32, vidx: u32, group: u32) -> vec3f {
  let w = attr_word(a);
  let comp = (w >> 6u) & 7u;
  let indexed = (w & 3u) >= 2u;
  let own_index = indexed && (w & (1u << 26u)) != 0u;
  var off = attr_offset(a, w, vidx, select(0u, group, own_index));
  if (!own_index) { off += group * 3u * comp_size(comp); }
  let count = min((w >> 2u) & 15u, 3u);
  let slot = a - 9u;
  let frac = (ubuf.pad[slot / 6u] >> ((slot % 6u) * 5u)) & 31u;
  let le = indexed && (w & (1u << 25u)) != 0u;
  var v = vec3f(0.0);
  for (var i = 0u; i < count; i++) { v[i] = read_number(indexed, off + i * comp_size(comp), comp, frac, le); }
  return v;
}

fn read_color(a: u32, vidx: u32) -> vec4f {
  if (a == 0u) { return vec4f(1.0); }
  let w = attr_word(a);
  if ((w & 3u) == 0u) { return vec4f(1.0); }
  let indexed = (w & 3u) >= 2u;
  let le = indexed && (w & (1u << 25u)) != 0u;
  let r = read_raw(indexed, attr_offset(a, w, vidx, 0u));
  let bytes = vec4f(vec4u(r, r >> 8u, r >> 16u, r >> 24u) & vec4u(0xFFu));
  switch ((w >> 6u) & 7u) {
    case 0u: {
      let v = bswap16(r & 0xFFFFu, le);
      return vec4f(f32((v >> 11u) & 0x1Fu) / f32(0x1Fu), f32((v >> 5u) & 0x3Fu) / f32(0x3Fu), f32(v & 0x1Fu) / f32(0x1Fu), 1.0);
    }
    case 1u, 2u: { return vec4f(bytes.rgb, 255.0) / 255.0; }
    case 3u: {
      let v = bswap16(r & 0xFFFFu, le);
      return vec4f((vec4u(v >> 12u, v >> 8u, v >> 4u, v)) & vec4u(0x0Fu)) / f32(0x0Fu);
    }
    case 4u: {
      let raw = r & 0x00FFFFFFu;
      let v = select(((raw & 0x0000FFu) << 16u) | (raw & 0x00FF00u) | ((raw & 0xFF0000u) >> 16u), raw, le);
      return vec4f((vec4u(v >> 18u, v >> 12u, v >> 6u, v)) & vec4u(0x3Fu)) / f32(0x3Fu);
    }
    default: { return bytes / 255.0; }
  }
}

fn read_matrix(vidx: u32) -> u32 {
  let w = attr_word(0u);
  if ((w & 3u) == 0u) { return ubuf.current_pnmtx; }
  return (read_raw(false, attr_offset(0u, w, vidx, 0u)) & 0x3Fu) / 3u;
}

fn read_normal(vidx: u32, group: u32) -> vec3f {
  let w = attr_word(10u);
  if ((w & 3u) == 0u) { return vec3f(1.0, 0.0, 0.0); }
  return read_vec(10u, vidx, select(0u, group, ((w >> 2u) & 15u) == 9u));
}

fn lit(cw: u32, amb: vec4f, mat: vec4f, mask: u32, mv_pos: vec3f, mv_nrm: vec3f) -> vec4f {
  let material = vec4i(round(mat * 255.0));
  if ((cw & 1u) == 0u) { return vec4f(material) / 255.0; }
  let diff_fn = (cw >> 3u) & 3u;
  let attn_fn = (cw >> 5u) & 3u;
  var lighting = vec4i(round(amb * 255.0));
  for (var i = 0u; i < 8u; i++) {
    if ((mask & (1u << i)) == 0u) { continue; }
    let light = ubuf.lights[i];
    var ldir = light.pos - mv_pos;
    let dist2 = dot(ldir, ldir);
    let dist = sqrt(dist2);
    var attn = 1.0;
    if (attn_fn == 2u) {
      ldir = select(mv_nrm, ldir / max(dist, 1e-20), dist > 0.0);
    } else {
      ldir = ldir / dist;
      if (attn_fn == 1u) {
        let cosine = max(0.0, dot(ldir, light.dir));
        let cos_attn = dot(light.cos_att, vec3f(1.0, cosine, cosine * cosine));
        let dist_attn = dot(light.dist_att, vec3f(1.0, dist, dist2));
        attn = clamp(max(0.0, cos_attn) / dist_attn, -100000.0, 100000.0);
      } else {
        attn = select(0.0, max(0.0, dot(mv_nrm, light.dir)), dot(mv_nrm, ldir) >= 0.0);
        let powers = vec3f(1.0, attn, attn * attn);
        let cos_attn = dot(light.cos_att, powers);
        var dist_attn = dot(light.dist_att, powers);
        if (diff_fn != 0u) { dist_attn = dot(normalize(light.dist_att), powers); }
        attn = select(select(0.0, 1.0, cos_attn > 0.0), max(0.0, cos_attn / dist_attn), dist_attn != 0.0);
      }
    }
    var diff = 1.0;
    if (diff_fn == 1u) { diff = dot(ldir, mv_nrm); }
    if (diff_fn == 2u) { diff = max(0.0, dot(ldir, mv_nrm)); }
    lighting = lighting + vec4i(round(attn * diff * light.color * 255.0));
  }
  let lacc = clamp(lighting, vec4i(0), vec4i(255));
  return vec4f((material * (lacc + (lacc >> vec4u(7u)))) >> vec4u(8u)) / 255.0;
}

fn channel(i: u32, vertex_color: vec4f, mv_pos: vec3f, mv_nrm: vec3f) -> vec4f {
  let c = ubuf.gen[24][i];
  let a = ubuf.gen[24][i + 2u];
  let rgb = lit(c, select(ubuf.cc[i * 4u], vertex_color, (c & 2u) != 0u), select(ubuf.cc[i * 4u + 1u], vertex_color, (c & 4u) != 0u),
                ubuf.light_state[i], mv_pos, mv_nrm).rgb;
  let alpha = lit(a, select(ubuf.cc[i * 4u + 2u], vertex_color, (a & 2u) != 0u), select(ubuf.cc[i * 4u + 3u], vertex_color, (a & 4u) != 0u),
                  ubuf.light_state[i + 2u], mv_pos, mv_nrm).a;
  return vec4f(rgb, alpha);
}

@vertex
fn vs_main(@builtin(vertex_index) vidx: u32, @builtin(instance_index) iidx: u32) -> VertexOutput {
  var out: VertexOutput;
  let line_mode = ubuf.gen[25].x >> 24u;
  let viewport_scale = ubuf.render_viewport_size / max(ubuf.logical_viewport_size, vec2f(1.0));
  let line_size = ubuf.line_width * min(viewport_scale.x, viewport_scale.y);
  let x_sign = select(-1.0, 1.0, (vidx & 1u) != 0u);
  let use_b = vidx >= 2u;
  var v = vidx;
  let first = iidx * select(1u, 2u, line_mode == 1u);
  if (line_mode == 3u) { v = iidx; }
  if (line_mode == 1u || line_mode == 2u) { v = select(first, first + 1u, use_b); }

  let in_pos = read_vec(9u, v, 0u);
  let in_mtx = read_matrix(v);
  let mv_pos = vec4f(in_pos, 1.0) * ubuf.postex_mtx[in_mtx];
  let clip = vec4f(mv_pos, 1.0) * ubuf.proj;
  out.pos = clip;
  if (line_mode == 3u) {
    let offset_px = vec2f(x_sign, select(-1.0, 1.0, use_b)) * (line_size / 2.0);
    out.pos = vec4f(clip.xy + (offset_px * 2.0) / ubuf.render_viewport_size * clip.w, clip.zw);
  } else if (line_mode != 0u) {
    let clip_a = vec4f(vec4f(read_vec(9u, first, 0u), 1.0) * ubuf.postex_mtx[read_matrix(first)], 1.0) * ubuf.proj;
    let clip_b = vec4f(vec4f(read_vec(9u, first + 1u, 0u), 1.0) * ubuf.postex_mtx[read_matrix(first + 1u)], 1.0) * ubuf.proj;
    let delta_px = (clip_b.xy / clip_b.w - clip_a.xy / clip_a.w) / 2.0 * ubuf.render_viewport_size;
    let dir_px = select(vec2f(1.0, 0.0), normalize(delta_px), dot(delta_px, delta_px) > 1e-10);
    let offset_px = vec2f(-dir_px.y, dir_px.x) * (line_size / 2.0) * x_sign;
    out.pos = vec4f(clip.xy + (offset_px * 2.0) / ubuf.render_viewport_size * clip.w, clip.zw);
  }
  let gx_pixel_center_correction = vec2f(-1.0, 1.0) / (6.0 * max(abs(ubuf.render_viewport_size), vec2f(1.0)));
  out.pos = vec4f(out.pos.xy + out.pos.w * gx_pixel_center_correction, out.pos.zw);
  let nrm_tmp = vec4f(read_normal(v, 0u), 0.0) * ubuf.nrm_mtx[min(in_mtx, 9u)];
  let mv_nrm = select(nrm_tmp, normalize(nrm_tmp), dot(nrm_tmp, nrm_tmp) > 1e-10);

  let more = ubuf.gen[25].y;
  out.cc0 = channel(0u, read_color((more >> 20u) & 15u, v), mv_pos, mv_nrm);
  out.cc1 = channel(1u, read_color((more >> 24u) & 15u, v), mv_pos, mv_nrm);

  let dual = (more & (1u << 17u)) != 0u;
  var tc: array<vec3f, 8>;
  for (var i = 0u; i < min((ubuf.gen[25].x >> 8u) & 0xFFu, 8u); i++) {
    let w = tcg_word(i);
    let kind = w & 15u;
    let src = (w >> 4u) & 31u;
    var t = vec4f(0.0, 0.0, 1.0, 1.0);
    if (src >= 4u && src <= 11u) {
      t = vec4f(0.0, 0.0, 1.0, 1.0);
      if ((attr_word(src + 9u) & 3u) != 0u) { t = vec4f(read_vec(src + 9u, v, 0u).xy, 1.0, 1.0); }
    } else if (src == 0u) {
      t = vec4f(in_pos, 1.0);
    } else if (src >= 1u && src <= 3u) {
      t = vec4f(read_normal(v, src - 1u), 1.0);
    } else if (src == 19u || src == 20u) {
      t = vec4f(read_color(src - 8u, v).rgb, 1.0);
    }
    if ((w & (1u << 9u)) != 0u) { t.z = 1.0; }
    var p = vec3f(t.xy, 1.0);
    if (kind < 2u) {
      if ((w & (1u << 23u)) != 0u) {
        let row = read_raw(false, attr_offset(i + 1u, attr_word(i + 1u), v, 0u)) & 0x3Fu;
        p = t * ubuf.postex_mtx[row / 3u];
      } else if ((w & (1u << 15u)) != 0u) {
        p = t.xyz;
      } else {
        p = t * ubuf.postex_mtx[(w >> 10u) & 31u];
      }
      if (kind == 1u) { p.z = 1.0; }
    }
    if (dual) {
      if ((w & (1u << 16u)) != 0u) { p = normalize(p); }
      if ((w & (1u << 22u)) == 0u) { p = vec4f(p, 1.0) * ubuf.postmtx[(w >> 17u) & 31u]; }
    }
    if (kind < 2u && p.z == 0.0) {
      p.x = clamp(p.x / 2.0, -1.0, 1.0);
      p.y = clamp(p.y / 2.0, -1.0, 1.0);
    }
    if (line_mode != 0u && (ubuf.line_texcoord_mask & (1u << i)) != 0u) {
      if (line_mode == 3u) {
        if ((vidx & 1u) != 0u) { p.x += ubuf.line_tex_offset; }
        if (use_b) { p.y += ubuf.line_tex_offset; }
      } else if ((vidx & 1u) != 0u) {
        p.y += ubuf.line_tex_offset;
      }
    }
    tc[i] = p;
  }
  out.t0 = tc[0];
  out.t1 = tc[1];
  out.t2 = tc[2];
  out.t3 = tc[3];
  out.t4 = tc[4];
  out.t5 = tc[5];
  out.t6 = tc[6];
  out.t7 = tc[7];
  return out;
}

var<private> frag: VertexOutput;
var<private> ind_coord: array<vec3i, 4>;
var<private> tev_coord: vec2i;
// The four registers by name: an array indexed by the setup would live in memory instead of registers.
var<private> reg0: vec4f;
var<private> reg1: vec4f;
var<private> reg2: vec4f;
var<private> reg3: vec4f;

fn get_reg(i: u32) -> vec4f {
  switch (i) {
    case 0u: { return reg0; }
    case 1u: { return reg1; }
    case 2u: { return reg2; }
    default: { return reg3; }
  }
}

fn set_reg_color(i: u32, v: vec3f) {
  switch (i) {
    case 0u: { reg0 = vec4f(v, reg0.a); }
    case 1u: { reg1 = vec4f(v, reg1.a); }
    case 2u: { reg2 = vec4f(v, reg2.a); }
    default: { reg3 = vec4f(v, reg3.a); }
  }
}

fn set_reg_alpha(i: u32, v: f32) {
  switch (i) {
    case 0u: { reg0.a = v; }
    case 1u: { reg1.a = v; }
    case 2u: { reg2.a = v; }
    default: { reg3.a = v; }
  }
}

fn fixed_uv(i: u32) -> vec2i {
  if ((ubuf.gen[25].x & 0xFF00u) == 0u) { return vec2i(0); }
  var t: vec3f;
  switch (i) {
    case 0u: { t = frag.t0; }
    case 1u: { t = frag.t1; }
    case 2u: { t = frag.t2; }
    case 3u: { t = frag.t3; }
    case 4u: { t = frag.t4; }
    case 5u: { t = frag.t5; }
    case 6u: { t = frag.t6; }
    default: { t = frag.t7; }
  }
  var uv = t.xy;
  if ((tcg_word(i) & 15u) == 0u && t.z != 0.0) { uv = t.xy / t.z; }
  return vec2i(uv * ubuf.texcoord_scale[i].xy * 128.0);
}

// Only ever called with values every pixel of the draw shares.
fn sample_map(map: u32, uv: vec2f) -> vec4f {
  let bias = ubuf.tex_size_bias[map].z;
  switch (map) {
    case 0u: { return textureSampleBias(tex0, tex0_samp, uv, bias); }
    case 1u: { return textureSampleBias(tex1, tex1_samp, uv, bias); }
    case 2u: { return textureSampleBias(tex2, tex2_samp, uv, bias); }
    case 3u: { return textureSampleBias(tex3, tex3_samp, uv, bias); }
    case 4u: { return textureSampleBias(tex4, tex4_samp, uv, bias); }
    case 5u: { return textureSampleBias(tex5, tex5_samp, uv, bias); }
    case 6u: { return textureSampleBias(tex6, tex6_samp, uv, bias); }
    default: { return textureSampleBias(tex7, tex7_samp, uv, bias); }
  }
}

fn indirect_stage(k: u32) {
  let w = ubuf.gen[26][k];
  if ((w & (1u << 16u)) == 0u) { return; }
  var uv = vec2i(0);
  if ((w & 15u) < 8u) { uv = fixed_uv(w & 7u); }
  let map = (w >> 4u) & 7u;
  uv = uv >> vec2u((w >> 8u) & 15u, (w >> 12u) & 15u);
  ind_coord[k] = tev_byte_vec3f(sample_map(map, vec2f(uv) / (ubuf.tex_size_bias[map].xy * 128.0)).abg);
}

fn wrap_coord(wrap: u32, value: i32) -> i32 {
  if (wrap == 0u) { return value; }
  if (wrap >= 6u) { return 0; }
  return value & (((256 << 7u) >> (wrap - 1u)) - 1);
}

fn stage_texture(k: u32) -> vec4f {
  let w = ubuf.gen[k].w;
  let coord = w & 15u;
  let map = (w >> 4u) & 15u;
  var base = vec2i(0);
  if (coord < 8u) { base = fixed_uv(coord); }
  if (INDIRECT && (w & (1u << 10u)) != 0u) {
    var moved = vec2i(0);
    let mtx = (w >> 21u) & 15u;
    if (mtx != 0u && (w & (1u << 13u)) != 0u) {
      let format = (w >> 14u) & 3u;
      var c = ind_coord[(w >> 11u) & 3u] >> vec3u(select(format + 2u, 0u, format == 0u));
      let bias_sel = (w >> 16u) & 7u;
      c += vec3i(vec3u(bias_sel, bias_sel >> 1u, bias_sel >> 2u) & vec3u(1u)) * select(1, -128, format == 0u);
      let m = ((mtx - 1u) & 3u) * 2u;
      let c0 = ubuf.ind_mtx[m];
      let c1 = ubuf.ind_mtx[m + 1u];
      if (mtx < 4u) {
        moved = vec2i((c0.x * c.x + c0.z * c.y + c1.x * c.z) >> 3u, (c0.y * c.x + c0.w * c.y + c1.y * c.z) >> 3u);
      } else if (coord < 8u) {
        moved = (base * vec2i(select(c.y, c.x, mtx < 8u))) >> vec2u(8u);
      }
      if (c1.z >= 0) { moved = moved >> vec2u(u32(c1.z)); } else { moved = moved << vec2u(u32(-c1.z)); }
    }
    let wrapped = vec2i(wrap_coord((w >> 25u) & 7u, base.x), wrap_coord((w >> 28u) & 7u, base.y)) + moved;
    if ((w >> 31u) != 0u) { tev_coord += wrapped; } else { tev_coord = wrapped; }
    tev_coord = tev_s24_fixed_vec2i(tev_coord);
    base = tev_coord;
  } else {
    base = tev_s24_fixed_vec2i(base);
  }
  if ((w & (1u << 9u)) != 0u) { return sample_map(map, vec2f(base) / (ubuf.tex_size_bias[map & 7u].xy * 128.0)); }
  return vec4f(select(0.0, 1.0, (ubuf.gen[25].x & 0xFF00u) != 0u));
}

fn pick(v: vec4f, i: u32) -> f32 { return select(select(v.x, v.y, i == 1u), select(v.z, v.w, i == 3u), i >= 2u); }

fn swizzle(v: vec4f, s: u32) -> vec4f {
  if (s == 0xE4u) { return v; }
  return vec4f(pick(v, s & 3u), pick(v, (s >> 2u) & 3u), pick(v, (s >> 4u) & 3u), pick(v, (s >> 6u) & 3u));
}

fn konst(sel: u32) -> vec4f {
  if (sel < 8u) { return vec4f(f32(8u - sel) / 8.0); }
  let k = ubuf.kcolor[sel & 3u];
  if (sel < 16u) { return k; }
  return vec4f(pick(k, (sel - 16u) >> 2u));
}

fn color_arg(arg: u32, tex: vec4f, ras: vec4f, k: vec3f) -> vec3f {
  switch (arg) {
    case 0u, 2u, 4u, 6u: { return get_reg(arg >> 1u).rgb; }
    case 1u, 3u, 5u, 7u: { return vec3f(get_reg(arg >> 1u).a); }
    case 8u: { return tex.rgb; }
    case 9u: { return vec3f(tex.a); }
    case 10u: { return ras.rgb; }
    case 11u: { return vec3f(ras.a); }
    case 12u: { return vec3f(1.0); }
    case 13u: { return vec3f(0.5); }
    case 14u: { return k; }
    default: { return vec3f(0.0); }
  }
}

fn alpha_arg(arg: u32, tex: f32, ras: f32, k: f32) -> f32 {
  if (arg < 4u) { return get_reg(arg).a; }
  if (arg == 4u) { return tex; }
  if (arg == 5u) { return ras; }
  return select(0.0, k, arg == 6u);
}

fn bias_of(op: u32) -> i32 {
  let b = (op >> 4u) & 3u;
  return select(select(0, -128, b == 2u), 128, b == 1u);
}

// Comparisons of 8, 16 and 24 bits on the color inputs, shared by the color and alpha halves.
fn compare_wide(op: u32, a: vec3f, b: vec3f) -> bool {
  var weights = vec3f(1.0, 0.0, 0.0);
  if (op >= 10u) { weights.y = 256.0; }
  if (op >= 12u) { weights.z = 65536.0; }
  let x = round(dot(a * 255.0, weights));
  let y = round(dot(b * 255.0, weights));
  return select(x > y, x == y, (op & 1u) != 0u);
}

fn stage_combine(k: u32, texel: vec4f) {
  let g = ubuf.gen[k];
  let tex = swizzle(texel, (g.z >> 18u) & 0xFFu);
  var ras = vec4f(0.0);
  let chan = (g.y >> 22u) & 7u;
  if (chan < 2u) {
    ras = swizzle(select(frag.cc0, frag.cc1, chan == 1u), (g.z >> 10u) & 0xFFu);
  } else if (INDIRECT && chan < 4u) {
    let sel = (g.w >> 19u) & 3u;
    if (sel != 0u && (g.w & (1u << 13u)) != 0u) {
      var masks = array<u32, 4>(0xF8u, 0xE0u, 0xF0u, 0xF8u);
      var bump = f32(u32(ind_coord[(g.w >> 11u) & 3u][sel - 1u]) & masks[(g.w >> 14u) & 3u]) / 255.0;
      if (chan == 3u) { bump = bump * (255.0 / 248.0); }
      ras = vec4f(bump);
    }
  }
  let kc = konst(g.z & 31u).rgb;
  let ka = konst((g.z >> 5u) & 31u).a;
  let ca = tev_overflow_vec3f(color_arg(g.x & 15u, tex, ras, kc));
  let cb = tev_overflow_vec3f(color_arg((g.x >> 4u) & 15u, tex, ras, kc));
  let cc = tev_overflow_vec3f(color_arg((g.x >> 8u) & 15u, tex, ras, kc));
  let cd = color_arg((g.x >> 12u) & 15u, tex, ras, kc);
  let aa = tev_overflow_f32(alpha_arg((g.x >> 16u) & 7u, tex.a, ras.a, ka));
  let ab = tev_overflow_f32(alpha_arg((g.x >> 19u) & 7u, tex.a, ras.a, ka));
  let ac = tev_overflow_f32(alpha_arg((g.x >> 22u) & 7u, tex.a, ras.a, ka));
  let ad = alpha_arg((g.x >> 25u) & 7u, tex.a, ras.a, ka);

  let co = g.y & 0x7FFu;
  let cop = co & 15u;
  var color: vec3f;
  if (cop < 2u) {
    color = tev_regular_vec3f(ca, cb, cc, cd, bias_of(co), (co >> 6u) & 3u, cop == 1u);
  } else if (cop < 14u) {
    color = select(vec3f(0.0), cc, compare_wide(cop, ca, cb)) + cd;
  } else {
    let x = round(ca * 255.0);
    let y = round(cb * 255.0);
    color = select(vec3f(0.0), cc, select(x > y, x == y, cop == 15u)) + cd;
  }
  let ao = (g.y >> 11u) & 0x7FFu;
  let aop = ao & 15u;
  var alpha: f32;
  if (aop < 2u) {
    alpha = tev_regular_f32(aa, ab, ac, ad, bias_of(ao), (ao >> 6u) & 3u, aop == 1u);
  } else if (aop < 14u) {
    alpha = select(0.0, ac, compare_wide(aop, ca, cb)) + ad;
  } else {
    let x = round(aa * 255.0);
    let y = round(ab * 255.0);
    alpha = select(0.0, ac, select(x > y, x == y, aop == 15u)) + ad;
  }
  if ((co & 0x100u) != 0u) { color = clamp(color, vec3f(0.0), vec3f(1.0)); }
  else { color = clamp(color, vec3f(-1024.0 / 255.0), vec3f(1023.0 / 255.0)); }
  if ((ao & 0x100u) != 0u) { alpha = clamp(alpha, 0.0, 1.0); }
  else { alpha = clamp(alpha, -1024.0 / 255.0, 1023.0 / 255.0); }
  set_reg_color((co >> 9u) & 3u, color);
  set_reg_alpha((ao >> 9u) & 3u, alpha);
}

fn alpha_test(comp: u32, ref_value: u32, value: u32) -> bool {
  switch (comp) {
    case 0u: { return false; }
    case 1u: { return value < ref_value; }
    case 2u: { return value == ref_value; }
    case 3u: { return value <= ref_value; }
    case 4u: { return value > ref_value; }
    case 5u: { return value != ref_value; }
    case 6u: { return value >= ref_value; }
    default: { return true; }
  }
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4f {
  let counts = ubuf.gen[25].x;
  let stages = counts & 0xFFu;
  frag = in;
  if (INDIRECT) {
    indirect_stage(0u);
    indirect_stage(1u);
    indirect_stage(2u);
    indirect_stage(3u);
  }
  tev_coord = vec2i(0);
  reg0 = ubuf.regs[0];
  reg1 = ubuf.regs[1];
  reg2 = ubuf.regs[2];
  reg3 = ubuf.regs[3];
  //STAGES
  let last = ubuf.gen[max(stages, 1u) - 1u].y;
  var prev = vec4f(get_reg((last >> 9u) & 3u).rgb, get_reg((last >> 20u) & 3u).a);

  let fog_type = (ubuf.gen[25].y >> 8u) & 15u;
  if (fog_type != 0u) {
    let fogZCoord = u32(round(clamp(FOG_DEPTH, 0.0, 1.0) * 16777216.0));
    var fogZe: f32;
    if ((fog_type & 8u) == 0u) {
      fogZe = (ubuf.fog.a * 16777216.0) / (ubuf.fog.b - f32(fogZCoord >> u32(ubuf.fog.pad)));
    } else {
      fogZe = ubuf.fog.a * f32(fogZCoord) / 16777216.0;
    }
    if ((ubuf.gen[25].y & (1u << 16u)) != 0u) {
      let offset = (2.0 * (in.pos.x / ubuf.fog.range_base.y)) - 1.0 - ubuf.fog.range_base.x;
      let index = clamp(9.0 - abs(offset) * 9.0, 0.0, 9.0);
      let lower = u32(index);
      let upper = lower + 1u;
      let k = mix(ubuf.fog.range_k[lower >> 2u][lower & 3u], ubuf.fog.range_k[upper >> 2u][upper & 3u], fract(index));
      fogZe *= sqrt(offset * offset + k * k) / k;
    }
    let fogF = clamp(fogZe - ubuf.fog.c, 0.0, 1.0);
    var fogZ = fogF;
    switch (fog_type & 7u) {
      case 4u: { fogZ = 1.0 - exp2(-8.0 * fogF); }
      case 5u: { fogZ = 1.0 - exp2(-8.0 * fogF * fogF); }
      case 6u: { fogZ = exp2(-8.0 * (1.0 - fogF)); }
      case 7u: { let f = 1.0 - fogF; fogZ = exp2(-8.0 * f * f); }
      default: {}
    }
    prev = vec4f(mix(prev.rgb, ubuf.fog.color.rgb, clamp(fogZ, 0.0, 1.0)), prev.a);
  }
  prev = tev_overflow_vec4f(prev);
  if (!DISCARDS) { return prev; }
  let test = ubuf.gen[25].z;
  let value = u32(round(clamp(prev.a, 0.0, 1.0) * 255.0));
  let pass0 = alpha_test(test & 15u, (test >> 16u) & 0xFFu, value);
  let pass1 = alpha_test((test >> 4u) & 15u, test >> 24u, value);
  var passed: bool;
  switch ((test >> 8u) & 3u) {
    case 1u: { passed = pass0 || pass1; }
    case 2u: { passed = pass0 != pass1; }
    case 3u: { passed = pass0 == pass1; }
    default: { passed = pass0 && pass1; }
  }
  if (!passed) { discard; }
  return prev;
}
)""";

static_assert(GX_TG_TEX0 == 4 && GX_TG_TEX7 == 11 && GX_TG_COLOR0 == 19 && GX_VA_TEX0 == 13 && GX_VA_CLR0 == 11 &&
              GX_TG_MTX3x4 == 0 && GX_TG_MTX2x4 == 1 && GX_AF_SPOT == 1 && GX_AF_NONE == 2 && GX_DF_CLAMP == 2 &&
              GX_TEV_COMP_RGB8_EQ == 15 && GX_ITM_S0 == 5 && GX_ITM_T0 == 9 && GX_ITW_0 == 6 && GX_ITW_256 == 1);
} // namespace

void simplify_pipeline_config(PipelineConfig& config) noexcept {
  // What is drawn into: settings that lead to the same blending and depth test.
  if (!config.depthCompare) {
    config.depthFunc = GX_ALWAYS;
    config.depthUpdate = false;
  }
  if (config.dstAlpha != UINT32_MAX) {
    config.dstAlpha = 0; // the value itself comes with the draw
  }
  if (!config.colorUpdate && !config.alphaUpdate) {
    config.blendMode = GX_BM_NONE;
  }
  const bool targetHasAlpha = config.pixelFmt == GX_PF_RGBA6_Z24;
  if (!targetHasAlpha) {
    for (auto* const factor : {&config.blendFacSrc, &config.blendFacDst}) {
      *factor = *factor == GX_BL_DSTALPHA ? GX_BL_ONE : *factor == GX_BL_INVDSTALPHA ? GX_BL_ZERO : *factor;
    }
  }
  if (config.blendMode == GX_BM_BLEND && config.blendFacSrc == GX_BL_ONE && config.blendFacDst == GX_BL_ZERO) {
    config.blendMode = GX_BM_NONE;
  }
  if (config.blendMode != GX_BM_BLEND) {
    config.blendFacSrc = config.blendFacDst = GX_BL_ZERO;
  }
  if (config.blendMode != GX_BM_LOGIC) {
    config.blendOp = GX_LO_CLEAR;
  }
  const auto needs_alpha = [](GXBlendFactor f) { return f == GX_BL_DSTALPHA || f == GX_BL_INVDSTALPHA; };
  if (!needs_alpha(config.blendFacSrc) && !needs_alpha(config.blendFacDst)) {
    config.pixelFmt = GX_PF_RGB8_Z24;
  }

  // How a pixel is worked out: settings nothing reads.
  auto& s = config.shaderConfig;
  if (is_general_config(s)) {
    return;
  }
  for (auto& attr : s.attrs) {
    attr.frac = 0; // comes with the draw
  }
  const bool zTexture = tev_z_texture_enabled(s);
  const auto has_konst = [](const TevStage& t) {
    const auto& c = t.colorPass;
    return c.a == GX_CC_KONST || c.b == GX_CC_KONST || c.c == GX_CC_KONST || c.d == GX_CC_KONST;
  };
  const auto has_konst_alpha = [](const TevStage& t) {
    const auto& a = t.alphaPass;
    return a.a == GX_CA_KONST || a.b == GX_CA_KONST || a.c == GX_CA_KONST || a.d == GX_CA_KONST;
  };
  const auto has_raster = [](const TevStage& t) {
    const auto& c = t.colorPass;
    const auto& a = t.alphaPass;
    const auto ras = [](GXTevColorArg x) { return x == GX_CC_RASC || x == GX_CC_RASA; };
    return ras(c.a) || ras(c.b) || ras(c.c) || ras(c.d) || a.a == GX_CA_RASA || a.b == GX_CA_RASA || a.c == GX_CA_RASA ||
           a.d == GX_CA_RASA;
  };
  std::array<TevSwap, MaxTevSwap> swaps{};
  u32 swapCount = 0;
  bool swapsFit = true;
  const auto place_swap = [&](GXTevSwapSel sel) {
    const TevSwap& swap = s.tevSwapTable[sel];
    for (u32 i = 0; i < swapCount; ++i) {
      if (swaps[i] == swap) {
        return static_cast<GXTevSwapSel>(i);
      }
    }
    if (swapCount == MaxTevSwap) {
      swapsFit = false;
      return sel;
    }
    swaps[swapCount] = swap;
    return static_cast<GXTevSwapSel>(swapCount++);
  };
  std::array<TevStage, MaxTevStages> stages = s.tevStages;
  for (u32 i = 0; i < s.tevStageCount; ++i) {
    auto& t = stages[i];
    const auto texture = tev_stage_texture_dependency(s, i);
    const bool raster = has_raster(t);
    if (!has_konst(t)) {
      t.kcSel = GX_TEV_KCSEL_1;
    }
    if (!has_konst_alpha(t)) {
      t.kaSel = GX_TEV_KASEL_1;
    }
    for (auto* const op : {&t.colorOp, &t.alphaOp}) {
      if (op->op != GX_TEV_ADD && op->op != GX_TEV_SUB) {
        op->bias = GX_TB_ZERO; // comparisons know neither
        op->scale = GX_CS_SCALE_1;
      }
    }
    if (!raster) {
      t.channelId = GX_COLOR_NULL;
    }
    t.tevSwapRas = raster ? place_swap(t.tevSwapRas) : GX_TEV_SWAP0;
    t.tevSwapTex = texture.combinerUsesTexture ? place_swap(t.tevSwapTex) : GX_TEV_SWAP0;
    if (!texture.combinerUsesTexture && !zTexture) {
      t.texMapId = GX_TEXMAP_NULL;
      if (!texture.needsFixedTexcoordState) {
        t.texCoordId = GX_TEXCOORD_NULL;
      }
    }
    const bool bump = t.channelId == GX_ALPHA_BUMP || t.channelId == GX_ALPHA_BUMPN;
    if (t.indTexMtxId == GX_ITM_OFF) {
      t.indTexBiasSel = GX_ITB_NONE;
      if (!bump) {
        t.indTexStage = GX_INDTEXSTAGE0;
        t.indTexFormat = GX_ITF_8;
      }
    }
    if (!bump) {
      t.indTexAlphaSel = GX_ITBA_OFF;
    }
    t.indTexUseOrigLOD = false;
  }
  for (u32 i = s.tevStageCount; i < MaxTevStages; ++i) {
    stages[i] = {};
  }
  if (swapsFit) {
    s.tevStages = stages;
    s.tevSwapTable = swaps;
  }
  const auto info = build_shader_info(s);
  for (u32 i = 0; i < MaxIndStages; ++i) {
    if (!info.usedIndStages.test(i)) {
      s.indStages[i] = {};
    }
  }
  if (info.usedIndStages.none()) {
    s.numIndStages = 0;
  }
  for (u32 i = 0; i < MaxColorChannels / 2; ++i) {
    if (!info.sampledColorChannels.test(i)) {
      s.colorChannels[i] = {};
      s.colorChannels[i + GX_ALPHA0] = {};
    }
  }
  bool dual = false;
  for (u32 i = 0; i < MaxTexCoord; ++i) {
    auto& t = s.tcgs[i];
    if (!info.sampledTexCoords.test(i)) {
      t = {};
      t.src = static_cast<GXTexGenSrc>(GX_TG_TEX0 + i);
      continue;
    }
    if (!s.dualTexEnabled) {
      t.normalize = false;
      t.postMtx = GX_PTIDENTITY;
    }
    if (info.indexAttr.test(GX_VA_TEX0MTXIDX + i)) {
      t.mtx = GX_IDENTITY; // each vertex names its own
    }
    dual = dual || t.normalize || t.postMtx != GX_PTIDENTITY;
  }
  s.dualTexEnabled = dual;
  auto& alpha = s.alphaCompare;
  for (const auto& [comp, ref] : {std::pair{&alpha.comp0, &alpha.ref0}, std::pair{&alpha.comp1, &alpha.ref1}}) {
    if ((*comp == GX_GEQUAL && *ref == 0) || (*comp == GX_LEQUAL && *ref == 255)) {
      *comp = GX_ALWAYS;
    } else if ((*comp == GX_LESS && *ref == 0) || (*comp == GX_GREATER && *ref == 255)) {
      *comp = GX_NEVER;
    }
    if (*comp == GX_ALWAYS || *comp == GX_NEVER) {
      *ref = 0;
    }
  }
  if (alpha.op == GX_AOP_OR && (alpha.comp0 == GX_ALWAYS || alpha.comp1 == GX_ALWAYS)) {
    alpha = {};
  }
}

bool is_general_config(const ShaderConfig& config) noexcept { return config.fogType == kGeneralMark; }

bool general_shader_covers(const ShaderConfig& config) noexcept { return !tev_z_texture_enabled(config); }

PipelineConfig general_pipeline_config(const PipelineConfig& config) noexcept {
  return general_config(config, 0);
}

std::vector<PipelineConfig> lean_general_configs(const PipelineConfig& config) noexcept {
  std::vector<PipelineConfig> out;
  const Variant need = needed_variant(config.shaderConfig);
  for (u32 id = kGeneralVariants; id-- > 1;) { // leanest first
    if (variant_of(id).covers(need)) {
      out.push_back(general_config(config, id));
    }
  }
  return out;
}

wgpu::ShaderModule build_general_shader(const ShaderConfig& config) noexcept {
  const Variant variant = variant_of(config.vtxStride);
  std::string source{shader_maths()};
  source += fmt::format("const DISCARDS = {};\nconst INDIRECT = {};\n", variant.discards, variant.indirect);
  source += kGeneralSource;
  const auto replace = [&](std::string_view what, const std::string& with) {
    source.replace(source.find(what), what.size(), with);
  };
  // Written out one by one: a texture lookup inside a loop is not allowed everywhere.
  std::string stages;
  for (u32 i = 0; i < variant.stages; ++i) {
    stages += fmt::format("if ({0}u < stages) {{ stage_combine({0}u, stage_texture({0}u)); }}\n  ", i);
  }
  replace("//STAGES", stages);
  replace("FOG_DEPTH", UseReversedZ ? "1.0 - in.pos.z" : "in.pos.z");
  wgpu::ShaderSourceWGSL wgsl{};
  wgsl.code = source.c_str();
  const wgpu::ShaderModuleDescriptor descriptor{.nextInChain = &wgsl, .label = "GX General Shader"};
  return webgpu::g_device.CreateShaderModule(&descriptor);
}

GeneralSetup pack_general_setup(const ShaderConfig& config) noexcept {
  GeneralSetup out{};
  const auto info = build_shader_info(config);
  for (u32 i = 0; i < config.tevStageCount && i < MaxTevStages; ++i) {
    const auto& s = config.tevStages[i];
    const auto texture = tev_stage_texture_dependency(config, i);
    u32* const w = &out[i * 4];
    w[0] = underlying(s.colorPass.a) | underlying(s.colorPass.b) << 4 | underlying(s.colorPass.c) << 8 |
           underlying(s.colorPass.d) << 12 | underlying(s.alphaPass.a) << 16 | underlying(s.alphaPass.b) << 19 |
           underlying(s.alphaPass.c) << 22 | underlying(s.alphaPass.d) << 25;
    w[1] = op_bits(s.colorOp) | op_bits(s.alphaOp) << 11 | channel_bits(s.channelId) << 22;
    w[2] = underlying(s.kcSel) | underlying(s.kaSel) << 5 | swap_bits(config.tevSwapTable[s.tevSwapRas]) << 10 |
           swap_bits(config.tevSwapTable[s.tevSwapTex]) << 18;
    const bool samples = tev_texture_sample_enabled(texture, texture.combinerUsesTexture);
    w[3] = (texture.texCoordId >= 0 ? static_cast<u32>(texture.texCoordId) : 15u) |
           (texture.texMapId >= 0 ? static_cast<u32>(texture.texMapId) : 0u) << 4 | (samples ? 1u << 9 : 0u) |
           (texture.needsFixedTexcoordState ? 1u << 10 : 0u) | (underlying(s.indTexStage) & 3u) << 11 |
           (s.indTexStage < config.numIndStages ? 1u << 13 : 0u) | underlying(s.indTexFormat) << 14 |
           underlying(s.indTexBiasSel) << 16 | underlying(s.indTexAlphaSel) << 19 | underlying(s.indTexMtxId) << 21 |
           underlying(s.indTexWrapS) << 25 | underlying(s.indTexWrapT) << 28 | (s.indTexAddPrev ? 1u << 31 : 0u);
  }
  for (u32 i = 0; i <= GX_VA_TEX7; ++i) {
    const auto& a = config.attrs[i];
    if (a.attrType != GX_NONE) {
      out[64 + i] = a.attrType | (a.cnt & 15u) << 2 | a.compType << 6 | a.offset << 9 | a.stride << 17 |
                    (a.le ? 1u << 25 : 0u) | (a.nrmIndexCount == 3 ? 1u << 26 : 0u);
    }
  }
  for (u32 i = 0; i < config.numTexGens && i < MaxTexCoord; ++i) {
    const auto& t = config.tcgs[i];
    const u32 src = t.src == GX_MAX_TEXGENSRC ? static_cast<u32>(GX_TG_TEX0) + i : underlying(t.src);
    const u32 slot = std::min<u32>(underlying(t.mtx) / 3u, MaxPostexMtx - 1);
    const u32 post = t.postMtx == GX_PTIDENTITY ? 0u : (underlying(t.postMtx) - underlying(GX_PTTEXMTX0)) / 3u;
    out[88 + i] = underlying(t.type) | src << 4 | (t.inputFormAB11 ? 1u << 9 : 0u) | slot << 10 |
                  (t.mtx == GX_IDENTITY ? 1u << 15 : 0u) | (t.normalize ? 1u << 16 : 0u) | post << 17 |
                  (t.postMtx == GX_PTIDENTITY ? 1u << 22 : 0u) |
                  (info.indexAttr.test(GX_VA_TEX0MTXIDX + i) ? 1u << 23 : 0u);
  }
  for (u32 i = 0; i < MaxColorChannels; ++i) {
    const auto& c = config.colorChannels[i];
    out[96 + i] = (c.lightingEnabled ? 1u : 0u) | (c.ambSrc == GX_SRC_VTX ? 2u : 0u) | (c.matSrc == GX_SRC_VTX ? 4u : 0u) |
                  underlying(c.diffFn) << 3 | underlying(c.attnFn) << 5;
  }
  const auto color_attr = [&](u32 channel) {
    return static_cast<u32>(std::max(shader_vertex_color_attr(config, channel), 0));
  };
  out[100] = config.tevStageCount | config.numTexGens << 8 | config.numIndStages << 16 | config.lineMode << 24;
  out[101] = config.vtxStride | config.fogType << 8 | (config.fogRangeAdjust ? 1u << 16 : 0u) |
             (config.dualTexEnabled ? 1u << 17 : 0u) | color_attr(0) << 20 | color_attr(1) << 24;
  const auto& alpha = config.alphaCompare;
  out[102] = underlying(alpha.comp0) | underlying(alpha.comp1) << 4 | underlying(alpha.op) << 8 |
             (alpha.ref0 & 0xFFu) << 16 | (alpha.ref1 & 0xFFu) << 24;
  for (u32 i = 0; i < config.numIndStages && i < MaxIndStages; ++i) {
    if (info.usedIndStages.test(i) && config.indStages[i].texMapId < MaxTextures) {
      const auto& s = config.indStages[i];
      const int coord = tev_effective_texcoord(config, s.texCoordId);
      out[104 + i] = (coord >= 0 ? static_cast<u32>(coord) : 15u) | underlying(s.texMapId) << 4 |
                     ind_scale_shift(s.scaleS) << 8 | ind_scale_shift(s.scaleT) << 12 | 1u << 16;
    }
  }
  return out;
}

ShaderInfo general_shader_info(const ShaderInfo& own) noexcept {
  ShaderInfo info = own;
  info.general = true;
  info.sampledTexCoords.set();
  info.sampledTextures.set();
  info.sampledKColors.set();
  info.sampledColorChannels.set();
  info.loadsTevRegRgb.set();
  info.usesPTTexMtx.set();
  info.usedIndTexMtxs.set();
  info.usesFog = true;
  info.lightingEnabled = true;
  auto& layout = info.matrixLayout;
  layout.absolutePosRegion = true;
  layout.postexCount = MaxPostexMtx;
  layout.nrmCount = MaxPnMtx;
  for (u32 i = 0; i < MaxPostexMtx; ++i) {
    layout.postexSlots[i] = static_cast<u8>(i);
  }
  for (u32 i = 0; i < MaxPnMtx; ++i) {
    layout.nrmSlots[i] = static_cast<u8>(i);
  }
  info.uniformSize = MaxUniformSize;
  return info;
}

std::vector<PipelineConfig> general_pipelines(u32 samples) {
  struct Depth {
    bool test;
    GXCompare func;
    bool write;
  };
  struct Blend {
    GXBlendMode mode;
    GXBlendFactor src, dst;
    GXLogicOp op;
  };
  static constexpr Depth depths[] = {
      {true, GX_LEQUAL, true}, {true, GX_LEQUAL, false},  {false, GX_ALWAYS, false}, {true, GX_ALWAYS, true},
      {true, GX_LESS, true},   {true, GX_ALWAYS, false},  {true, GX_GEQUAL, false},
  };
  // Every blend the game's source asks for, plus those its data has been seen to ask for.
  static constexpr Blend blends[] = {
      {GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR}, {GX_BM_NONE, GX_BL_ZERO, GX_BL_ZERO, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR},         {GX_BM_SUBTRACT, GX_BL_ZERO, GX_BL_ZERO, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_ONE, GX_BL_ONE, GX_LO_CLEAR},              {GX_BM_BLEND, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_ONE, GX_BL_INVSRCALPHA, GX_LO_CLEAR},      {GX_BM_BLEND, GX_BL_ONE, GX_BL_INVSRCCLR, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_SRCCLR, GX_LO_CLEAR},      {GX_BM_BLEND, GX_BL_ZERO, GX_BL_SRCCLR, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_ZERO, GX_BL_INVSRCCLR, GX_LO_CLEAR},       {GX_BM_BLEND, GX_BL_ZERO, GX_BL_INVSRCALPHA, GX_LO_CLEAR},
      {GX_BM_BLEND, GX_BL_ZERO, GX_BL_SRCALPHA, GX_LO_CLEAR},        {GX_BM_BLEND, GX_BL_ZERO, GX_BL_ONE, GX_LO_CLEAR},
  };
  std::vector<PipelineConfig> out;
  const auto add = [&](GXCullMode cull, const Depth& depth, const Blend& blend, bool color, bool alpha, bool fixedAlpha) {
    PipelineConfig config{};
    config.msaaSamples = samples;
    config.depthCompare = depth.test;
    config.depthFunc = depth.func;
    config.depthUpdate = depth.write;
    config.cullMode = cull;
    config.blendMode = blend.mode;
    config.blendFacSrc = blend.src;
    config.blendFacDst = blend.dst;
    config.blendOp = blend.op;
    config.pixelFmt = GX_PF_RGB8_Z24;
    config.dstAlpha = fixedAlpha ? 0u : UINT32_MAX;
    config.colorUpdate = color;
    config.alphaUpdate = alpha;
    simplify_pipeline_config(config);
    config = general_pipeline_config(config);
    if (std::none_of(out.begin(), out.end(), [&](const PipelineConfig& c) { return std::memcmp(&c, &config, sizeof(c)) == 0; })) {
      out.push_back(config);
    }
  };
  // Likeliest first: they are built in this order.
  for (const auto& depth : depths) {
    for (const auto& blend : blends) {
      for (const auto cull : {GX_CULL_BACK, GX_CULL_NONE, GX_CULL_FRONT}) {
        add(cull, depth, blend, true, false, false);
        add(cull, depth, blend, true, true, false);
        add(cull, depth, blend, true, true, true);
      }
    }
    for (const auto cull : {GX_CULL_BACK, GX_CULL_NONE, GX_CULL_FRONT}) {
      add(cull, depth, blends[1], false, false, false);
      add(cull, depth, blends[1], false, true, false);
      add(cull, depth, blends[1], false, true, true);
    }
  }
  return out;
}
} // namespace aurora::gx
