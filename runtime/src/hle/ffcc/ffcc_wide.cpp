// Widescreen.
// The game knows only a 4:3 screen of 640 x 448, and all of its rules stay with that one: where the camera goes, what the
// menus look like, where a name stands. The graphics card is told something else (gx_transform.cpp): what fills 4:3 is
// drawn into the middle of a wider picture. A camera then shows more to the left and the right, and menus keep their shape.
// What is left for here:
// - what covers the screen, and effects that take a copy of it to bend, blur or shine through, work with the whole picture;
// - scenery, characters and shadows at the sides must not be left out as if nobody could see them.
#if defined(RECOMP_PROJECT_FFCC)
#include "ffcc_wide.h"
#include "online/online_share.h"
#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_config.h"

#include <aurora/gfx.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <dolphin/vi.h>
#include <unordered_set>
#include <utility>
#include <vector>

extern "C" {
void func_800164C4(CpuContext*); void func_80016FB0(CpuContext*); void func_80023B4C(CpuContext*); void func_8002FDB0(CpuContext*);
void func_80038050(CpuContext*); void func_80042010(CpuContext*); void func_800462B8(CpuContext*); void func_800771C4(CpuContext*);
void func_80078ED4(CpuContext*); void func_8007D0E4(CpuContext*); void func_800D7FF8(CpuContext*); void func_800DE8C4(CpuContext*);
void func_800E46DC(CpuContext*); void func_800F67E0(CpuContext*); void func_80107744(CpuContext*); void func_80109B6C(CpuContext*);
void func_80023014(CpuContext*); void func_80095F58(CpuContext*); void func_800235C0(CpuContext*); void func_801432E0(CpuContext*); void func_801862A0(CpuContext*); void func_80104594(CpuContext*); void func_80054588(CpuContext*); void func_800D6110(CpuContext*); void func_800907C4(CpuContext*); void func_80090AA4(CpuContext*); void func_80087EF0(CpuContext*);
}
bool FfccOnlineTravelling();

namespace {
constexpr uint32_t kEffectNow = 0x8032ED50u;              // ppvMng: the effect that is being drawn
constexpr uint32_t kCameraShape = 0x802687A8u + 0x94, kEffectShape = 0x80275DA0u;       // CameraPcs.m_screenMatrix, ppvScreenMatrix
bool g_wideOn = RuntimeConfigFile::WidescreenEnabled(true), g_whole = false;
float g_wide = 1;
struct Shape { uint32_t at; std::array<uint32_t, 4> was, set; };
std::array<Shape, 2> g_shapes{{{kCameraShape, {}, {}}, {kEffectShape, {}, {}}}};

void Turn(bool whole) {
    g_whole = whole;
    for (Shape& s : g_shapes) for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t now = ::Memory::Read32(s.at + i * 4);
        if (whole) {
            s.was[i] = now;
            s.set[i] = std::bit_cast<uint32_t>(std::bit_cast<float>(now) / g_wide);
            ::Memory::Write32(s.at + i * 4, s.set[i]);
        } else if (now == s.set[i]) ::Memory::Write32(s.at + i * 4, s.was[i]);           // else: a new one was set meanwhile
    }
    FfccWide::MiddleAgain(whole);
}
bool Covers(const CpuContext* ctx) { return ctx->fpr[1].d <= 0 && ctx->fpr[1].d + ctx->fpr[3].d >= 640; }
} // namespace

namespace FfccWide {
float Factor() { return g_wide; }
bool Whole() { return g_whole; }
bool Enabled() { return g_wideOn; }
void SetEnabled(bool on) { g_wideOn = on; }
void Surface(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;
    const float factor = float(width) / float(height) * 0.75f;
    const bool wide = g_wideOn && factor > 1.001f;
    if (wide) { VIUnlockAspectRatio(); AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH); }
    else { AuroraSetViewportPolicy(AURORA_VIEWPORT_FIT); VILockAspectRatio(4, 3); }
    if (!g_whole) g_wide = wide ? factor : 1.0f;
}
Scope::Scope(bool whole, bool wanted) : m_changed(wanted && g_wide != 1 && g_whole != whole) { if (m_changed) Turn(whole); }
Scope::~Scope() { if (m_changed) Turn(!g_whole); }
} // namespace FfccWide

extern "C" void wide_blur_800164c4(CpuContext* ctx) { FfccWide::Screen whole; func_800164C4(ctx); }          // CGraphic::RenderBlur
REGISTER_NATIVE_FUNCTION_AS(0x800164C4, wide_blur_800164c4, "wide_blur_800164c4");
extern "C" void wide_depth_80016fb0(CpuContext* ctx) { FfccWide::Screen whole; func_80016FB0(ctx); }          // CGraphic::RenderDOF
REGISTER_NATIVE_FUNCTION_AS(0x80016FB0, wide_depth_80016fb0, "wide_depth_80016fb0");
extern "C" void wide_shadows_80038050(CpuContext* ctx) { FfccWide::Screen whole; func_80038050(ctx); }          // CCameraPcs::GetShadowRect: whose shadows are wanted
REGISTER_NATIVE_FUNCTION_AS(0x80038050, wide_shadows_80038050, "wide_shadows_80038050");
extern "C" void wide_water_80042010(CpuContext* ctx) { FfccWide::Screen whole; func_80042010(ctx); }          // CMaterialMan::SetUnderWaterTex
REGISTER_NATIVE_FUNCTION_AS(0x80042010, wide_water_80042010, "wide_water_80042010");
extern "C" void wide_overlap_800771c4(CpuContext* ctx) { FfccWide::Screen whole; func_800771C4(ctx); }          // CCharaPcs::drawOverlap
REGISTER_NATIVE_FUNCTION_AS(0x800771C4, wide_overlap_800771c4, "wide_overlap_800771c4");
extern "C" void wide_texshadow_80078ed4(CpuContext* ctx) { FfccWide::Screen whole; func_80078ED4(ctx); }          // CCharaPcs::drawMakeTexShadow
REGISTER_NATIVE_FUNCTION_AS(0x80078ED4, wide_texshadow_80078ed4, "wide_texshadow_80078ed4");
extern "C" void wide_mana_800d7ff8(CpuContext* ctx) { FfccWide::Screen whole; func_800D7FF8(ctx); }          // SetEnvMap (pppYmMana)
REGISTER_NATIVE_FUNCTION_AS(0x800D7FF8, wide_mana_800d7ff8, "wide_mana_800d7ff8");
extern "C" void wide_mana1_800d6110(CpuContext* ctx) { FfccWide::Screen whole; func_800D6110(ctx); }          // Mana_BeforeDrawCallback: who carries it, mirrored in the myrrh
REGISTER_NATIVE_FUNCTION_AS(0x800D6110, wide_mana1_800d6110, "wide_mana1_800d6110");
extern "C" void wide_mana2_80107744(CpuContext* ctx) { FfccWide::Screen whole; func_80107744(ctx); }          // Mana2_BeforeDrawCallback
REGISTER_NATIVE_FUNCTION_AS(0x80107744, wide_mana2_80107744, "wide_mana2_80107744");
extern "C" void wide_mirror_800e46dc(CpuContext* ctx) { FfccWide::Screen whole; func_800E46DC(ctx); }          // drawParaboloidMap
REGISTER_NATIVE_FUNCTION_AS(0x800E46DC, wide_mirror_800e46dc, "wide_mirror_800e46dc");
// A wider circle for the chalice: what is given for the original's size is multiplied for as long as this lives.
namespace {
class Grown {
public:
    ~Grown() { for (const auto& [at, v] : m_before) ::Memory::Write32(at, v); }
    void Times(uint32_t at, float by) { const uint32_t v = ::Memory::Read32(at); m_before.emplace_back(at, v); ::Memory::Write32(at, std::bit_cast<uint32_t>(std::bit_cast<float>(v) * by)); }
    void Set(uint32_t at, uint32_t to) { m_before.emplace_back(at, ::Memory::Read32(at)); ::Memory::Write32(at, to); }
private:
    std::vector<std::pair<uint32_t, uint32_t>> m_before;
};
void GrowMatrix(Grown& grown, uint32_t matrix, float by) { for (uint32_t row = 0; row < 3; ++row) for (uint32_t column = 0; column < 3; ++column) grown.Times(matrix + row * 16 + column * 4, by); }      // where it stands stays
std::pair<uint32_t, uint32_t> EffectNow() { const uint32_t effect = ::Memory::Read32(kEffectNow); return {effect, ::Memory::Read32(effect + 0x34)}; }      // and its m_currentFrame: another effect may get the same place later
std::pair<uint32_t, uint32_t> g_chalice;               // the effect with the chalice's circle, as it was drawn last
uint32_t EffectData(const CpuContext* ctx, uint32_t index) { return ctx->gpr[3] + 0x80 + ::Memory::Read32(::Memory::Read32(ctx->gpr[5] + 0xC) + index * 4); }
} // namespace

// pppRenderMiasma: the chalice's circle. It also notes how far that reaches, which is what the game goes by.
extern "C" void wide_miasma_80109b6c(CpuContext* ctx) {
    FfccWide::Screen whole;
    Grown grown;
    if (const float wider = FfccOnline::ChaliceCircle(); wider != 1) {
        grown.Times(EffectData(ctx, 3), wider);
        GrowMatrix(grown, ctx->gpr[3] + 0x10, wider);             // m_localMatrix
    }
    g_chalice = EffectNow();
    func_80109B6C(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80109B6C, wide_miasma_80109b6c, "wide_miasma_80109b6c");
// pppDrawDrawMdlTs: a model with a moving texture. In the chalice's effect, right after the circle, that is the orange wave along its edge.
extern "C" void wide_wave_80087ef0(CpuContext* ctx) {
    Grown grown;
    if (const float wider = FfccOnline::ChaliceCircle(); wider != 1 && g_chalice == EffectNow()) GrowMatrix(grown, ctx->gpr[3] + 0x40, wider);      // m_drawMatrix
    func_80087EF0(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80087EF0, wide_wave_80087ef0, "wide_wave_80087ef0");

// pppFrameYmMiasma, pppRenderYmMiasma: green mist and sparks all along the circle's edge, a little inside of the radius given for them.
// A longer edge needs more of them. There is room for the widest circle from the start, as the options may change at any time.
namespace {
constexpr float kMostWisps = FfccOnline::kWidestCircle / 100.0f;
std::unordered_set<uint32_t> g_roomy;                  // the blocks with that much room
void Wisps(Grown& grown, uint32_t step, float by) {
    const uint32_t v = ::Memory::Read32(step + 0xC);             // m_particleCount and two unused bytes
    grown.Set(step + 0xC, uint32_t(std::lround(float(v >> 16) * by)) << 16 | (v & 0xFFFF));
}
} // namespace
extern "C" void wide_wisps_80090aa4(CpuContext* ctx) {
    const uint32_t step = ctx->gpr[4], data = EffectData(ctx, 2);
    const float wider = FfccOnline::ChaliceCircle();
    const bool first = ::Memory::Read32(data) == 0, roomy = first ? FfccOnlineTravelling() : g_roomy.contains(::Memory::Read32(data));
    {
        Grown grown;
        if (roomy) Wisps(grown, step, kMostWisps);
        if (wider != 1) {
            for (const uint32_t at : {0x58u, 0x5Cu, 0x60u}) grown.Times(step + at, wider);
            for (const uint32_t at : {0x1Cu, 0x20u, 0x24u}) ::Memory::Write32(data + at, std::bit_cast<uint32_t>(std::bit_cast<float>(::Memory::Read32(data + at)) * wider));
        }
        func_80090AA4(ctx);
        if (wider != 1) for (const uint32_t at : {0x1Cu, 0x20u, 0x24u}) ::Memory::Write32(data + at, std::bit_cast<uint32_t>(std::bit_cast<float>(::Memory::Read32(data + at)) / wider));
    }
    if (const uint32_t block = ::Memory::Read32(data); first && block) { if (roomy) g_roomy.insert(block); else g_roomy.erase(block); }
}
REGISTER_NATIVE_FUNCTION_AS(0x80090AA4, wide_wisps_80090aa4, "wide_wisps_80090aa4");
extern "C" void wide_wisps2_800907c4(CpuContext* ctx) {
    Grown grown;
    const float wider = FfccOnline::ChaliceCircle();
    if (const uint32_t data = EffectData(ctx, 2); wider != 1 && g_roomy.contains(::Memory::Read32(data))) Wisps(grown, ctx->gpr[4], wider);
    func_800907C4(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800907C4, wide_wisps2_800907c4, "wide_wisps2_800907c4");
extern "C" void wide_filter_801432e0(CpuContext* ctx) { FfccWide::Screen whole; func_801432E0(ctx); }          // pppRenderFilter
REGISTER_NATIVE_FUNCTION_AS(0x801432E0, wide_filter_801432e0, "wide_filter_801432e0");

extern "C" void wide_quad_80023b4c(CpuContext* ctx) { FfccWide::Screen whole(Covers(ctx)); func_80023B4C(ctx); }      // CUtil::RenderColorQuad
REGISTER_NATIVE_FUNCTION_AS(0x80023B4C, wide_quad_80023b4c, "wide_quad_80023b4c");

extern "C" void wide_picture_80023014(CpuContext* ctx) { FfccWide::Screen whole(Covers(ctx)); func_80023014(ctx); }      // CUtil::RenderTextureQuad
REGISTER_NATIVE_FUNCTION_AS(0x80023014, wide_picture_80023014, "wide_picture_80023014");
extern "C" void wide_picture2_800235c0(CpuContext* ctx) { FfccWide::Screen whole(Covers(ctx)); func_800235C0(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x800235C0, wide_picture2_800235c0, "wide_picture2_800235c0");

// CMenuPcs::SetAttrFmt: corners without a colour or a picture (2) are only used for fades over the whole screen. Most of them
// stand written out where they are needed (DrawFilter), with no call of their own.
extern "C" void wide_format_80095f58(CpuContext* ctx) { FfccWide::Cover(ctx->gpr[4] == 2); func_80095F58(ctx); }
REGISTER_NATIVE_FUNCTION_AS(0x80095F58, wide_format_80095f58, "wide_format_80095f58");

// CMapMng::SetViewMtx(view, projection): what part of the map is looked at.
extern "C" void wide_mapview_8002fdb0(CpuContext* ctx) {
    const uint32_t at = ctx->gpr[5], was = ::Memory::Read32(at);
    const bool narrow = FfccWide::Factor() != 1 && !g_whole;
    if (narrow) ::Memory::Write32(at, std::bit_cast<uint32_t>(std::bit_cast<float>(was) / FfccWide::Factor()));
    func_8002FDB0(ctx);
    if (narrow) ::Memory::Write32(at, was);
}
REGISTER_NATIVE_FUNCTION_AS(0x8002FDB0, wide_mapview_8002fdb0, "wide_mapview_8002fdb0");

// CGObject::boundCheck: who is on the screen, and where; the place is kept in 4:3, as for the names.
extern "C" void wide_seen_8007d0e4(CpuContext* ctx) {
    const uint32_t place = ctx->gpr[3] + 0x68;
    const bool wide = FfccWide::Factor() != 1 && !g_whole;
    { FfccWide::Screen whole; func_8007D0E4(ctx); }
    if (wide) ::Memory::Write32(place, std::bit_cast<uint32_t>(std::bit_cast<float>(::Memory::Read32(place)) * FfccWide::Factor()));
}
REGISTER_NATIVE_FUNCTION_AS(0x8007D0E4, wide_seen_8007d0e4, "wide_seen_8007d0e4");

// CGraphicPcs::drawSFCircle(outer, inner, x, y, ...): a fade around somebody. It comes in the whole picture's numbers.
extern "C" void wide_circle_800462b8(CpuContext* ctx) {
    if (g_whole) {
        ctx->gpr[6] = uint32_t(int32_t(std::lround(320 + (int32_t(ctx->gpr[6]) - 320) * g_wide)));
        if (ctx->gpr[4] == 0x500) ctx->gpr[4] = uint32_t(std::lround(0x500 * g_wide));
    }
    FfccWide::Middle middle;
    func_800462B8(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x800462B8, wide_circle_800462b8, "wide_circle_800462b8");

// pppFrameLensFlare looks whether something stands before the sun, pixel by pixel; then its place is wanted in 4:3 again.
extern "C" void wide_flare_800de8c4(CpuContext* ctx) {
    const uint32_t work = ctx->gpr[3] + 0x80 + ::Memory::Read32(::Memory::Read32(ctx->gpr[5] + 0xC) + 8), x = work + 0x10, before = ::Memory::Read32(x);
    const bool wide = FfccWide::Factor() != 1 && !g_whole;
    { FfccWide::Screen whole; func_800DE8C4(ctx); }
    if (wide && ::Memory::Read32(x) != before) ::Memory::Write32(x, std::bit_cast<uint32_t>(320 + (std::bit_cast<float>(::Memory::Read32(x)) - 320) * FfccWide::Factor()));
}
REGISTER_NATIVE_FUNCTION_AS(0x800DE8C4, wide_flare_800de8c4, "wide_flare_800de8c4");

// C_MTXLightPerspective(m, fov, shape, ...): where in a copy of the screen something is.
extern "C" void wide_light_801862a0(CpuContext* ctx) {
    if (g_whole && std::fabs(ctx->fpr[2].d - 4.0 / 3) < 0.001) ctx->fpr[2].d *= g_wide;
    func_801862A0(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801862A0, wide_light_801862a0, "wide_light_801862a0");

// pppDrawMesh(model, places, ...): an effect with a model of its own. The skies and lights of the opening are such, flat and
// hardly wider than 4:3. Only there: what a spell lays on the ground is a flat model too, and keeps its size.
extern "C" void wide_backdrop_80054588(CpuContext* ctx) {
    constexpr uint32_t kScriptName = 0x8021EEC0u + 0xC7F4;             // "ff44_1" is the opening
    if (g_wide == 1 || ::Memory::Read32(kScriptName) != 0x66663434 || ::Memory::Read8(kScriptName + 4) != '_') { func_80054588(ctx); return; }
    const uint32_t model = ctx->gpr[3], n = ::Memory::Read16(model), at = ctx->gpr[4] ? ctx->gpr[4] : ::Memory::Read32(model + 0x2C);
    std::array<std::array<float, 3>, 128> corners;
    const uint32_t some = n <= corners.size() ? n : 0;
    for (uint32_t i = 0; i < some; ++i) for (uint32_t k = 0; k < 3; ++k) corners[i][k] = std::bit_cast<float>(::Memory::Read32(at + i * 12 + k * 4));
    FfccWide::Backdrop wide(std::span(corners.data(), some));
    func_80054588(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80054588, wide_backdrop_80054588, "wide_backdrop_80054588");

// THPSimpleDrawCurrentFrame: the film is 4:3, and what was drawn before it would be seen beside it.
extern "C" void wide_film_80104594(CpuContext* ctx) {
    if (FfccWide::Factor() != 1) {
        const CpuContext saved = *ctx;
        const uint32_t color = (ctx->gpr[1] -= 0x20) + 8;
        ::Memory::Write32(color, 0x000000FF);
        ctx->gpr[3] = 0x8032EC70; ctx->gpr[4] = color;                              // Util
        ctx->fpr[1].d = ctx->fpr[2].d = 0; ctx->fpr[3].d = 640; ctx->fpr[4].d = 448;
        wide_quad_80023b4c(ctx);
        *ctx = saved;
    }
    func_80104594(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80104594, wide_film_80104594, "wide_film_80104594");

// CMenuPcs::SetProjection: a window in a menu with something three-dimensional in it. The menus of the title, the camp
// and the map have it built in (DrawMoveMenu: our chalice at the bottom and the preview of a place; DrawLoadMenu: online_hooks.cpp).
#define WINDOW_IN_MENU(name, original) \
    extern "C" void original(CpuContext*); \
    extern "C" void name(CpuContext* ctx) { \
        FfccWide::MenuView(true); \
        original(ctx); \
        FfccWide::MenuView(false); \
    }
WINDOW_IN_MENU(wide_menuview_800f67e0, func_800F67E0)
WINDOW_IN_MENU(wide_mainmenu_800ecff0, func_800ECFF0)
WINDOW_IN_MENU(wide_drawchara_800f2034, func_800F2034)
WINDOW_IN_MENU(wide_titlemenu_800f7044, func_800F7044)
WINDOW_IN_MENU(wide_mcardmenu_800fa1cc, func_800FA1CC)
WINDOW_IN_MENU(wide_diarymenu_800fb440, func_800FB440)
WINDOW_IN_MENU(wide_movemenu_800f9248, func_800F9248)
#undef WINDOW_IN_MENU
REGISTER_NATIVE_FUNCTION_AS(0x800F67E0, wide_menuview_800f67e0, "wide_menuview_800f67e0");
REGISTER_NATIVE_FUNCTION_AS(0x800ECFF0, wide_mainmenu_800ecff0, "wide_mainmenu_800ecff0");
REGISTER_NATIVE_FUNCTION_AS(0x800F2034, wide_drawchara_800f2034, "wide_drawchara_800f2034");
REGISTER_NATIVE_FUNCTION_AS(0x800F7044, wide_titlemenu_800f7044, "wide_titlemenu_800f7044");
REGISTER_NATIVE_FUNCTION_AS(0x800F9248, wide_movemenu_800f9248, "wide_movemenu_800f9248");
REGISTER_NATIVE_FUNCTION_AS(0x800FA1CC, wide_mcardmenu_800fa1cc, "wide_mcardmenu_800fa1cc");
REGISTER_NATIVE_FUNCTION_AS(0x800FB440, wide_diarymenu_800fb440, "wide_diarymenu_800fb440");
#endif
