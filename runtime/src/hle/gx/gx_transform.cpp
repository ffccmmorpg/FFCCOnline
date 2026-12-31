// gx_transform.cpp - Viewport, Projection, and Matrix Functions
#include "isa/big_endian.h"
#include "gx_internal.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#if defined(RECOMP_PROJECT_FFCC)
#include "../ffcc/ffcc_wide.h"
#endif

namespace {
    static inline void SwapBeF32ArrayToHost(const uint32_t* srcBe, float* dst, size_t count) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(srcBe);
        for (size_t i = 0; i < count; ++i) {
            dst[i] = BigEndian::ReadFloat32(bytes + i * sizeof(uint32_t));
        }
    }

    static void UpdateProjectionVectorFromMatrix(const float* mtxRowMajor, GXProjectionType projType) {
        g_projectionVector[0] = (projType == GX_PERSPECTIVE) ? 0.0f : 1.0f;
        g_projectionVector[1] = mtxRowMajor[0];
        g_projectionVector[3] = mtxRowMajor[5];
        g_projectionVector[5] = mtxRowMajor[10];
        g_projectionVector[6] = mtxRowMajor[11];
        if (projType == GX_PERSPECTIVE) {
            g_projectionVector[2] = mtxRowMajor[2];
            g_projectionVector[4] = mtxRowMajor[6];
        } else {
            g_projectionVector[2] = mtxRowMajor[3];
            g_projectionVector[4] = mtxRowMajor[7];
        }
    }

    static void UpdateProjectionVectorFromProjV(const float* projV) {
        std::memcpy(g_projectionVector, projV, sizeof(g_projectionVector));
    }

}

// ============================================================================
// Viewport
// ============================================================================

#if defined(RECOMP_PROJECT_FFCC)
// FFCC's personal menus (hle/ffcc/ffcc_menus.cpp) are whole-screen menus drawn into a quarter: only what the GPU is told
// changes, the game keeps reading back its own numbers. 4 and up: nowhere.
static int g_quarter = -1;
static void QuarterViewport(float& l, float& t, float& w, float& h) {
    if (g_quarter < 0) return;
    l = l / 2 + (g_quarter & 1 ? 320.0f : 0.0f); t = t / 2 + (g_quarter & 2 ? 224.0f : 0.0f); w /= 2; h /= 2;
}
static void QuarterScissor(uint32_t& l, uint32_t& t, uint32_t& w, uint32_t& h) {
    if (g_quarter < 0) return;
    if (g_quarter > 3) { l = t = 0; w = h = 1; return; }
    const uint32_t r = std::min(l + w, 640u), b = std::min(t + h, 448u);
    l = std::min(l, 640u); t = std::min(t, 448u);
    w = std::max((r + 1) / 2 - l / 2, 1u); h = std::max((b + 1) / 2 - t / 2, 1u);
    l = l / 2 + (g_quarter & 1 ? 320u : 0u); t = t / 2 + (g_quarter & 2 ? 224u : 0u);
}
#else
static void QuarterViewport(float&, float&, float&, float&) {}
static void QuarterScissor(uint32_t&, uint32_t&, uint32_t&, uint32_t&) {}
#endif

#if defined(RECOMP_PROJECT_FFCC)
// Widescreen (hle/ffcc/ffcc_wide.cpp): what is drawn to all of the 640 x 448 is drawn into its middle, as wide as 4:3 is on
// this screen. Smaller viewports are pictures on their way into a texture and stay as they are, or windows in a menu.
static struct { float m[16] = {}; GXProjectionType type = GX_PERSPECTIVE; bool middle = true; } g_shape;
static bool g_allOfIt = true, g_inWindow = false;
static int g_menuView = 0;                              // how many of the menus' drawing functions we are in
static int g_side = 0;
static bool g_pulled = false;
static float g_menuWindow[4] = {};
static float g_place[12] = {};                          // where the next thing drawn stands before the camera
static float g_stretch = 1;
static float FromMiddle(float x) { return 320 + (x - 320) / FfccWide::Factor(); }
static void SendShape() {
    float m[16];
    std::memcpy(m, g_shape.m, sizeof(m));
    if (g_shape.middle && g_allOfIt && !(g_pulled && g_shape.type == GX_PERSPECTIVE)) for (int i = 0; i < 4; ++i) m[i] *= g_stretch / FfccWide::Factor();
    if (g_shape.middle && g_allOfIt && g_shape.type == GX_ORTHOGRAPHIC) m[3] += float(g_side) * (1 - 1 / FfccWide::Factor());
    GXSetProjection(m, g_shape.type);
}
static void SetShape(const float* m, GXProjectionType type) {
    std::memcpy(g_shape.m, m, sizeof(g_shape.m)); g_shape.type = type; g_shape.middle = !FfccWide::Whole();
    SendShape();
}
static void WideViewport(float& l, float t, float& w, float h) {
    const bool all = l == 0 && t == 0 && w == 640 && h == 448;
    const float window[4] = {l, t, w, h};
    if (g_menuView && (l != 0 || t != 0)) std::memcpy(g_menuWindow, window, sizeof(window));     // from the corner: a picture on its way into a texture
    g_inWindow = !all && w > 0 && std::memcmp(window, g_menuWindow, sizeof(window)) == 0;
    if (g_inWindow) { const float r = FromMiddle(l + w); l = FromMiddle(l); w = r - l; }
    if (all != g_allOfIt) { g_allOfIt = all; if (FfccWide::Factor() != 1) SendShape(); }
}
static void WideScissor(uint32_t& l, uint32_t& w) {
    if (!g_menuView || !g_inWindow || w >= 640 || FfccWide::Factor() == 1) return;
    const float r = std::ceil(FromMiddle(float(l + w)));
    l = uint32_t(std::max(0.0f, FromMiddle(float(l)))); w = uint32_t(r) - l;
}
static void ToSide(int side) { g_side = side; if (FfccWide::Factor() != 1 && g_shape.type == GX_ORTHOGRAPHIC) SendShape(); }
FfccWide::Side::Side(int side) { ToSide(side); }
FfccWide::Side::~Side() { ToSide(0); }
FfccWide::Pulled::Pulled(bool wanted) : m_on(wanted && Factor() != 1 && !g_pulled) { if (m_on) { g_pulled = true; SendShape(); } }
FfccWide::Pulled::~Pulled() { if (m_on) { g_pulled = false; SendShape(); } }
FfccWide::Backdrop::Backdrop(std::span<const std::array<float, 3>> corners) {
    const float wide = Factor();
    if (wide == 1 || corners.size() < 3 || g_shape.type != GX_PERSPECTIVE || !g_shape.middle || !g_allOfIt || g_pulled || g_quarter >= 0) return;
    std::vector<std::array<float, 2>> at;                     // on the screen: from -1 to 1 is 4:3
    float low = 1e9f, high = -1e9f, left = 1e9f, right = -1e9f;
    for (const auto& c : corners) {
        const auto along = [&](int r) { return g_place[r] * c[0] + g_place[r + 1] * c[1] + g_place[r + 2] * c[2] + g_place[r + 3]; };
        const float x = along(0), y = along(4), z = along(8);
        if (z >= 0) return;
        const auto seen = [&](int r) { return (g_shape.m[r] * x + g_shape.m[r + 1] * y + g_shape.m[r + 2] * z + g_shape.m[r + 3]) / -z; };
        at.push_back({seen(0), seen(4)});
        left = std::min(left, at.back()[0]); right = std::max(right, at.back()[0]);
        low = std::min(low, at.back()[1]); high = std::max(high, at.back()[1]);
    }
    if (left > -1 || right < 1) return;
    // It may be tilted: how far it reaches at one height after the other, wherever it filled 4:3 or nearly.
    float reach = wide;
    int filled = 0;
    const float from = std::max(low, -1.0f), to = std::min(high, 1.0f);
    for (int i = 0; i <= 64; ++i) {
        const float y = from + (to - from) * (float(i) + 0.05f) / 64.1f;
        float l = 1e9f, r = -1e9f;
        for (size_t a = 0; a < at.size(); ++a) for (size_t b = 0; b < at.size(); ++b) {
            if (at[a][1] > y || at[b][1] < y || at[a][1] == at[b][1]) continue;
            const float x = at[a][0] + (at[b][0] - at[a][0]) * (y - at[a][1]) / (at[b][1] - at[a][1]);
            l = std::min(l, x); r = std::max(r, x);
        }
        if (l > -0.8f || r < 0.8f) continue;                  // a corner may be missing at 4:3 too, and shows more here
        reach = std::min({reach, -l, r});
        if (l <= -1 && r >= 1) ++filled;
    }
    if (filled < 22 || reach >= wide) return;
    m_on = true;
    g_stretch = wide / reach;
    SendShape();
}
FfccWide::Backdrop::~Backdrop() { if (m_on) { g_stretch = 1; SendShape(); } }
void FfccWide::Cover(bool on) {
    if (g_shape.type != GX_ORTHOGRAPHIC || Whole() || g_shape.middle != on) return;
    g_shape.middle = !on;
    if (Factor() != 1) SendShape();
}
void FfccWide::MenuView(bool on) { g_menuView += on ? 1 : -1; }
void FfccWide::MiddleAgain(bool whole) {
    if (g_shape.type == GX_ORTHOGRAPHIC) { g_shape.middle = !whole; SendShape(); }
    else if (!whole && !g_shape.middle) { for (int i = 0; i < 4; ++i) g_shape.m[i] *= Factor(); g_shape.middle = true; }      // the wide camera's: the same again
}
#else
static void SetShape(const float* m, GXProjectionType type) { GXSetProjection(m, type); }
static void WideViewport(float&, float, float&, float) {}
static void WideScissor(uint32_t&, uint32_t&) {}
#endif

// Viewport and scissor go to aurora in guest EFB coordinates, mapped to the active render target
// exactly once inside gx::map_logical_viewport/map_logical_scissor. A prior VI origin/scale
// transform double-transformed menu viewports and broke 640x480 overscan, so it was removed.
extern "C" void GX__SetViewportJitter_80173378(float l, float t, float w, float h, float nz, float fz, uint32_t f) {
    g_viewportState[0]=l; g_viewportState[1]=t; g_viewportState[2]=w; g_viewportState[3]=h; g_viewportState[4]=nz; g_viewportState[5]=fz;
    WideViewport(l, t, w, h);
    QuarterViewport(l, t, w, h);
    GXSetViewportJitter(l, t, w, h, nz, fz, f);
}
PPC_NATIVE_OVERRIDE_VOID(80173378, GX__SetViewportJitter_80173378, (float l, float t, float w, float h, float nz, float fz, uint32_t f), (l, t, w, h, nz, fz, f));

extern "C" void GX__SetViewport_801733b4(float l, float t, float w, float h, float nz, float fz) {
    g_viewportState[0]=l; g_viewportState[1]=t; g_viewportState[2]=w; g_viewportState[3]=h; g_viewportState[4]=nz; g_viewportState[5]=fz;
    WideViewport(l, t, w, h);
    QuarterViewport(l, t, w, h);
    GXSetViewport(l, t, w, h, nz, fz);
}
PPC_NATIVE_OVERRIDE_VOID(801733b4, GX__SetViewport_801733b4, (float l, float t, float w, float h, float nz, float fz), (l, t, w, h, nz, fz));

extern "C" void GX__GetViewportv_801733e0(uint32_t oa) {
    // EGG::StateGX::GXSetViewport (0x802418D0) reads the current viewport unconditionally, and
    // every offscreen bake reaches it via its clear pass (0x8023DE7C) before building its own
    // projection, so arming the frustum-scale bypass here always beats the bake, including
    // RaceScene::createSubsystems's frame-boundary-less ones. Gated to one walk per GX frame to
    // skip the cross-TU call on repeats, while the first viewport read of each frame stays unthrottled.
    static int lastBypassFrame = -1;
    if (lastBypassFrame != g_gxFrameCount) {
        lastBypassFrame = g_gxFrameCount;
#if !defined(RECOMP_PROJECT_FFCC)
        AssertMkwOffscreenScreenBypass();
#endif
    }
    if (!oa) return; for(int i=0; i<6; ++i) WriteGuestFloat(oa + i*4, g_viewportState[i]);
}
PPC_NATIVE_OVERRIDE_VOID(801733e0, GX__GetViewportv_801733e0, (uint32_t oa), (oa));

extern "C" void GX__SetZScaleOffset_80173400(float s, float o) {
    GXSetZScaleOffset(s, o);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) {
            constexpr float kZ24Scale = 16777215.0f;
            Memory::WriteFloat32(gd + GxOff::ZOffset, kZ24Scale * o);
            Memory::WriteFloat32(gd + GxOff::ZScale, 1.0f + kZ24Scale * s);
            Memory::Write32(gd + GxOff::DirtyState, Memory::Read32(gd + GxOff::DirtyState) | 0x10000000u);
        }
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80173400, GX__SetZScaleOffset_80173400, (float s, float o), (s, o));

extern "C" void GX__SetScissorBoxOffset_801734e0(int32_t xo, int32_t yo) {
    GXSetScissorBoxOffset(xo, yo);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) Memory::Write16(gd + 2, 0);
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(801734e0, GX__SetScissorBoxOffset_801734e0, (int32_t xo, int32_t yo), (xo, yo));

// ============================================================================
// Scissor
// ============================================================================

extern "C" void GX__SetScissor_80173430(uint32_t l, uint32_t t, uint32_t w, uint32_t h) {
    g_scissorLeft=(int32_t)l; g_scissorTop=(int32_t)t; g_scissorWidth=(int32_t)w; g_scissorHeight=(int32_t)h;
    try { uint32_t gd=Memory::Read32(kGXDataPtrAddr); if(gd){
        uint32_t r148=Memory::Read32(gd + GxOff::SuScis0), r14c=Memory::Read32(gd + GxOff::SuScis1);
        uint32_t sx=g_scissorLeft+0x156, sy=g_scissorTop+0x156, ex=sx+g_scissorWidth-1, ey=sy+g_scissorHeight-1;
        Memory::Write32(gd + GxOff::SuScis0, ((sx<<12)&0x7ff000u)|(sy&0x7ffu)|(r148&0xff800800u));
        Memory::Write32(gd + GxOff::SuScis1, ((ex<<12)&0x7ff000u)|(ey&0x7ffu)|(r14c&0xff800800u));
        Memory::Write16(gd+2, 0);
    } } catch(...) {}
    // No viewport replay here: aurora recomputes viewport and scissor together
    // on every scissor change (set_logical_scissor -> apply_logical_render_state),
    // so re-issuing the current viewport would be duplicate work.
    WideScissor(l, w);
    QuarterScissor(l, t, w, h);
    GXSetScissor(l, t, w, h);
}
PPC_NATIVE_OVERRIDE_VOID(80173430, GX__SetScissor_80173430, (uint32_t l, uint32_t t, uint32_t w, uint32_t h), (l, t, w, h));

#if defined(RECOMP_PROJECT_FFCC)
void FfccSetQuarter(int quarter) {
    g_quarter = quarter;
    GX__SetViewport_801733b4(0, 0, 640, 448, 0, 1);
    GX__SetScissor_80173430(0, 0, 640, 448);
}
#endif

// ============================================================================
// Projection
// ============================================================================

extern "C" void GX__SetProjection_8017301c(uint32_t ma, uint32_t pt) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma, 64); float m[16];
    SwapBeF32ArrayToHost(raw, m, 16);
    SetShape(m, (GXProjectionType)pt);
    UpdateProjectionVectorFromMatrix(m, (GXProjectionType)pt);
}
PPC_NATIVE_OVERRIDE_VOID(8017301c, GX__SetProjection_8017301c, (uint32_t ma, uint32_t pt), (ma, pt));

extern "C" void GX__SetProjectionv_80173080(uint32_t pa) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(pa, 28); float v[7];
    SwapBeF32ArrayToHost(raw, v, 7);
    GXProjectionType pt=(v[0]!=0.f)?GX_ORTHOGRAPHIC:GX_PERSPECTIVE;
    float m[16]={0.f}; m[0]=v[1]; m[5]=v[3]; m[10]=v[5]; m[11]=v[6];
    if(pt==GX_PERSPECTIVE){ m[2]=v[2]; m[6]=v[4]; m[14]=-1.f; } else { m[3]=v[2]; m[7]=v[4]; m[15]=1.f; }
    SetShape(m, pt);
    UpdateProjectionVectorFromProjV(v);
}
PPC_NATIVE_OVERRIDE_VOID(80173080, GX__SetProjectionv_80173080, (uint32_t pa), (pa));

extern "C" void GX__GetProjectionv_801730cc(uint32_t pa) {
    uint8_t* out = static_cast<uint8_t*>(GuestToHostPtr(pa, 28));
    for (int i = 0; i < 7; ++i) {
        float value = g_projectionVector[i];
#if defined(RECOMP_PROJECT_FFCC)
        if ((i == 1 || i == 2) && FfccWide::Whole() && g_shape.middle) value /= FfccWide::Factor();
#endif
        BigEndian::WriteFloat32(out + i * sizeof(float), value);
    }
}
PPC_NATIVE_OVERRIDE_VOID(801730cc, GX__GetProjectionv_801730cc, (uint32_t pa), (pa));

// ============================================================================
// Matrix Loading
// ============================================================================

extern "C" void GX__LoadPosMtxImm_8017310c(uint32_t ma, uint32_t id) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma); float m[12];
    SwapBeF32ArrayToHost(raw, m, 12);
#if defined(RECOMP_PROJECT_FFCC)
    if (id == 0) std::memcpy(g_place, m, sizeof(m));
#endif
    GXLoadPosMtxImm((float(*)[4])m, id);
}
PPC_NATIVE_OVERRIDE_VOID(8017310c, GX__LoadPosMtxImm_8017310c, (uint32_t ma, uint32_t id), (ma, id));

extern "C" void GX__LoadPosMtxIndx_8017315c(uint32_t mi, uint32_t id) {
    const auto& arr=g_hleGxState.vtxArray[GX_POS_MTX_ARRAY];
    if(arr.base==0||arr.stride==0) return;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(arr.base+mi*arr.stride, 48);
    if(raw){ float m[12]; SwapBeF32ArrayToHost(raw,m,12); GXLoadPosMtxImm((float(*)[4])m,id); }
}
PPC_NATIVE_OVERRIDE_VOID(8017315c, GX__LoadPosMtxIndx_8017315c, (uint32_t mi, uint32_t id), (mi, id));

extern "C" void GX__LoadNrmMtxImm_80173188(uint32_t ma, uint32_t id) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma, 48); float m[12];
    SwapBeF32ArrayToHost(raw, m, 12); GXLoadNrmMtxImm((float(*)[4])m, id);
}
PPC_NATIVE_OVERRIDE_VOID(80173188, GX__LoadNrmMtxImm_80173188, (uint32_t ma, uint32_t id), (ma, id));

extern "C" void GX__LoadNrmMtxIndx3x3_801731e0(uint32_t mi, uint32_t id) {
    const auto& arr=g_hleGxState.vtxArray[GX_NRM_MTX_ARRAY];
    if(arr.base==0||arr.stride==0) return;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(arr.base+mi*arr.stride, 36);
    if(raw){
        float src[9]{};
        float m[12]{};
        SwapBeF32ArrayToHost(raw, src, 9);
        for (uint32_t row = 0; row < 3; ++row) {
            for (uint32_t col = 0; col < 3; ++col) {
                m[row * 4 + col] = src[row * 3 + col];
            }
        }
        GXLoadNrmMtxImm((float(*)[4])m, id);
    }
}
PPC_NATIVE_OVERRIDE_VOID(801731e0, GX__LoadNrmMtxIndx3x3_801731e0, (uint32_t mi, uint32_t id), (mi, id));

extern "C" void GX__LoadTexMtxImm_80173234(uint32_t ma, uint32_t id, uint32_t t) {
    size_t c=(t==(uint32_t)GX_MTX3x4)?12:8;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma,c*4); float l[12]={};
    SwapBeF32ArrayToHost(raw,l,c); GXLoadTexMtxImm(l, id, (GXTexMtxType)t);
}
PPC_NATIVE_OVERRIDE_VOID(80173234, GX__LoadTexMtxImm_80173234, (uint32_t ma, uint32_t id, uint32_t t), (ma, id, t));

extern "C" void GX__SetCurrentMtx_80173214(uint32_t id) { GXSetCurrentMtx(id); }
PPC_NATIVE_OVERRIDE_VOID(80173214, GX__SetCurrentMtx_80173214, (uint32_t id), (id));
