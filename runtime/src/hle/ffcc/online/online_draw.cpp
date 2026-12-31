#include "online_draw.h"
#include "../ffcc_controls.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" uint32_t g_dvdFstReservedBase;

namespace FfccOnline {
namespace {
// Game functions (PAL, config/GCCP01/symbols.txt).
constexpr uint32_t kMenuPcs = 0x802EA1C0u, kMenuFonts = 0xF8u, kSound = 0x802F26D4u;
constexpr uint32_t kDrawRect = 0x800958FCu, kSetTexture = 0x80095BD0u, kSetAttrFmt = 0x80095F58u, kDrawInit = 0x80096148u;
#if FFCC_JAPAN
// CFont's functions one by one: there is no DrawFont2, and the letters are too wide for our pages. They are as high as the
// European ones, but lie higher.
constexpr uint32_t kFontShadow = 0x80091F4Cu, kFontScaleX = 0x80091F68u, kFontScaleY = 0x80091F60u, kFontInit = 0x80091B28u;
constexpr uint32_t kFontTlut = 0x80091EB4u, kFontColor = 0x80091EFCu, kFontX = 0x80091FB8u, kFontY = 0x80091FB0u, kFontDraw = 0x80091A58u;
constexpr float kLatinWidth = 0.72f, kLower = 6;
#else
constexpr uint32_t kDrawFont2 = 0x8017AC40u, kFontScale = 0x80092A54u;
#endif
constexpr uint32_t kFontWidth = 0x80091F88u, kFontMargin = 0x80092A60u;
constexpr uint32_t kMatColor = 0x801A3974u, kBlendMode = 0x801A5CD8u, kZMode = 0x801A5D84u, kFog = 0x801A59BCu, kPlaySe = 0x800C63B8u;
constexpr uint32_t kColorAt = 0x4000u, kTextAt = 0x4100u;
constexpr float kFontMarginWidth = 0.0f;

uint32_t Font() { return ::Memory::Read32(kMenuPcs + kMenuFonts); }
void PutColor(uint32_t rgb, float alpha) {
    const float a = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
    ::Memory::Write32(Scratch() + kColorAt, rgb << 8 | uint32_t(a * 255.0f));
}
} // namespace

uint32_t Scratch() { return g_dvdFstReservedBase >= 0x90800000u ? g_dvdFstReservedBase - 0x400000u : 0x97000000u; }

void PutString(uint32_t addr, const std::string& text, size_t size) {
    for (size_t i = 0; i < size; ++i) ::Memory::Write8(addr + uint32_t(i), i < text.size() && i + 1 < size ? uint8_t(text[i]) : 0);
}

uint32_t GameCall(CpuContext* ctx, uint32_t target, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {
    ctx->gpr[3] = a; ctx->gpr[4] = b; ctx->gpr[5] = c; ctx->gpr[6] = d; ctx->gpr[7] = e;
    InvokeIndirectCpu(target, ctx);
    return ctx->gpr[3];
}

void PlaySound(CpuContext* ctx, int id) { GameCall(ctx, kPlaySe, kSound, uint32_t(id), 0x40, 0x7F, 0); }

#if FFCC_JAPAN
namespace {
void FontSet(CpuContext* ctx, uint32_t what, float value) { ctx->fpr[1].d = double(value); GameCall(ctx, what, Font()); }
void FontSize(CpuContext* ctx, const std::string& text, float scale) {
    const bool latin = std::all_of(text.begin(), text.end(), [](char c) { return uint8_t(c) < 0x80; });
    FontSet(ctx, kFontMargin, kFontMarginWidth);
    GameCall(ctx, kFontShadow, Font(), 1);
    FontSet(ctx, kFontScaleX, latin ? scale * kLatinWidth : scale); FontSet(ctx, kFontScaleY, scale);
}
} // namespace
#endif

Painter::Painter(CpuContext* ctx) : m_ctx(ctx) {
    PutColor(0, 0);
    for (int i = 1; i <= 4; ++i) ctx->fpr[i].d = 0;
    GameCall(ctx, kFog, 0, Scratch() + kColorAt);
}

void Painter::Ready() {
    if (!m_afterText) return;
    m_afterText = false;                       // text leaves its own drawing state behind
    GameCall(m_ctx, kDrawInit, kMenuPcs);
}

void Painter::Image(int slot, float x, float y, float w, float h, float u, float v, float sx, float sy, float alpha, uint32_t rgb, int flags) {
    uint32_t texture = 0;
    if (slot >= 0 && (!::Memory::TryRead32(kMenuPcs + 0x18Cu + uint32_t(slot) * 4u, texture) || texture < 0x80000000u)) return;
    Ready();
    GameCall(m_ctx, kSetAttrFmt, kMenuPcs, 0);
    PutColor(rgb, alpha);
    GameCall(m_ctx, kMatColor, 4, Scratch() + kColorAt);
    GameCall(m_ctx, kSetTexture, kMenuPcs, uint32_t(slot));
    GameCall(m_ctx, kBlendMode, 1, 4, 5, 1);
    GameCall(m_ctx, kZMode, 0, 7, 0);
    const float f[9] = {x, y, w, h, u, v, sx, sy, 0};
    for (int i = 0; i < 9; ++i) m_ctx->fpr[i + 1].d = double(f[i]);
    GameCall(m_ctx, kDrawRect, kMenuPcs, uint32_t(flags));
}

void Painter::Picture(uint32_t texture, float x, float y, float w, float h, float u, float v, float pw, float ph, float alpha, uint32_t rgb, int flags) {
    if (!texture) return;
    constexpr uint32_t first = kMenuPcs + 0x18Cu;          // lent to it for the moment
    const uint32_t was = ::Memory::Read32(first);
    ::Memory::Write32(first, texture);
    Image(0, x, y, pw, ph, u, v, w / pw, h / ph, alpha, rgb, flags);
    ::Memory::Write32(first, was);
}

void Painter::Shade(float x, float y, float w, float h, float alpha) { Image(-1, x, y, w, h, 0, 0, 1, 1, alpha, 0x000000); }

void Painter::Text(float x, float y, const std::string& text, int tint, float scale, float alpha) {
    if (text.empty()) return;
    m_afterText = true;
    PutColor(0xFFFFFF, alpha);
    PutString(Scratch() + kTextAt, text, 160);
#if FFCC_JAPAN
    FontSize(m_ctx, text, scale);
    GameCall(m_ctx, kFontInit, Font());
    GameCall(m_ctx, kFontTlut, Font(), uint32_t(tint));
    GameCall(m_ctx, kFontColor, Font(), Scratch() + kColorAt);
    FontSet(m_ctx, kFontX, std::trunc(x)); FontSet(m_ctx, kFontY, std::trunc(y + kLower * scale));
    GameCall(m_ctx, kFontDraw, Font(), Scratch() + kTextAt);
#else
    m_ctx->fpr[1].d = m_ctx->fpr[2].d = double(scale);
    m_ctx->fpr[3].d = kFontMarginWidth;
    m_ctx->gpr[8] = Scratch() + kTextAt;
    GameCall(m_ctx, kDrawFont2, kMenuPcs, uint32_t(int32_t(x)), uint32_t(int32_t(y)), Scratch() + kColorAt, uint32_t(tint));
#endif
}

float Painter::Width(const std::string& text, float scale) {
#if FFCC_JAPAN
    FontSize(m_ctx, text, scale);
#else
    m_ctx->fpr[1].d = double(scale);
    GameCall(m_ctx, kFontScale, Font());
    m_ctx->fpr[1].d = kFontMarginWidth;
    GameCall(m_ctx, kFontMargin, Font());
#endif
    PutString(Scratch() + kTextAt, text, 160);
    GameCall(m_ctx, kFontWidth, Font(), Scratch() + kTextAt);
    return float(m_ctx->fpr[1].d);
}

void Painter::Centered(float x, float y, const std::string& text, int tint, float scale, float alpha) {
    Text(x - Width(text, scale) / 2, y, text, tint, scale, alpha);
}

void Painter::Line(float x, float cy, const std::string& text, int tint, float scale, float side, float alpha) {
    constexpr float kMiddle = 16.7f;                   // from the top of a line to the middle of its capitals, at full size
    Text(std::round(side > 0 ? x - Width(text, scale) * side : x), std::round(cy - kMiddle * scale), text, tint, scale, alpha);
}

std::vector<std::string> Painter::Wrap(const std::string& text, float width, float scale) {
    std::vector<std::string> lines(1);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find_first_of(" \n", at);
        if (end == std::string::npos) end = text.size();
        const std::string word = text.substr(at, end - at);
        const std::string longer = lines.back().empty() ? word : lines.back() + " " + word;
        if (lines.back().empty() || Width(longer, scale) <= width) lines.back() = longer; else lines.push_back(word);
        if (end < text.size() && text[end] == '\n') lines.emplace_back();
        at = end + 1;
    }
    return lines;
}

void Painter::Title(const std::string& text) {
    Image(kArtCurl, 92, 12, 112, 56, 0, 0);
    Image(kArtCurl, 436, 12, 112, 56, 0, 0, 1, 1, 1, 0xFFFFFF, 8);
    Image(kArtFrames, 157, 10, 326, 56, 0, 368);
    Line(320, 38.5f, text, kGold, 1.1f, 0.5f);
}

void Painter::Panel(float x, float y, float w, float h) { Image(kArtFrames, x, y, 416, 264, 0, 0, w / 416, h / 264); }

void Painter::Window(float x, float y, float w, float h) {
    const float r = x + w - 32, b = y + h - 32, iw = w - 64, ih = h - 64;
    for (int i = 0; i < 4; ++i) Image(kArtWindow, i & 1 ? r : x, i & 2 ? b : y, 32, 32, 0, 0, 1, 1, 1, 0xFFFFFF, (i & 1 ? 8 : 0) | (i & 2 ? 4 : 0));
    for (int i = 0; i < 2; ++i) {
        Image(kArtWindow + 1, x + 32, i ? b : y, iw, 32, 0, 0, 1, 1, 1, 0xFFFFFF, i ? 4 : 0);
        Image(kArtWindow + 2, i ? r : x, y + 32, 32, ih, 0, 0, 1, 1, 1, 0xFFFFFF, i ? 8 : 0);
    }
    Image(kArtWindow + 3, x + 32, y + 32, iw, ih, 0, 0);
}

static float Pulse() {
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return float(0.5 + 0.5 * std::sin(t * 5.0));
}

void Painter::Glow(float x, float y, float w, float h) { Image(kArtGlow, x, y, 124, 48, 0, 0, w / 124, h / 48, 0.45f + 0.3f * Pulse()); }
void Painter::Hand(float x, float cy) { Image(kArtHand, x + 3 * Pulse(), cy - 16, 32, 32, 0, 0); }

void Painter::Plaque(float cx, float cy, float w, bool lit, const std::string& text) {
    const float s = w / 280;
    if (lit) Glow(cx - w * 0.6f, cy - 42 * s, w * 1.2f, 84 * s);
    Image(kArtFrames, cx - w / 2, cy - 30 * s, 280, 60, 0, 306, s, s, lit ? 1.0f : 0.7f);
    Line(cx, cy + 7.5f * s, text, lit ? kGold : kCream, 1.1f, 0.5f, lit ? 1.0f : 0.8f);
}

void Painter::Help(const std::string& text, bool left) {
    Shade(0, 384, 640, 40, 1);
    Image(kArtHelpBar, 0, 384, 640, 40, 0, 0);
    const std::string words = FfccControls::Hint(text);
    if (left) { Line(44, 404, words, kCream, std::min(0.7f, 0.7f * 410 / std::max(1.0f, Width(words, 0.7f)))); return; }
    Line(320, 404, words, kCream, std::min(0.85f, 0.85f * 600 / std::max(1.0f, Width(words, 0.85f))), 0.5f);
}

void Painter::Face(int tribe, int gender, int look, float x, float y, float size, float alpha) {
    Image(kArtFaces, x, y, 48, 48, float((gender * 4 + look) * 48), float(tribe * 48), size / 48, size / 48, alpha);
}

void Painter::Crown(float x, float y, float width, float alpha) {
    static const char* const rows[] = {"g....g....g", "gg..ggg..gg", "ggg.ggg.ggg", "ggggggggggg", "grgggrgggrg", "ddddddddddd"};
    const float s = width / 11;
    const auto runs = [&](bool shadow) {
        for (int r = 0; r < 6; ++r) for (int c = 0; c < 11;) {
            const char k = rows[r][c];
            int end = c + 1;
            while (end < 11 && rows[r][end] == k) ++end;
            const float e = shadow ? 1.2f : 0;
            if (k != '.') Image(-1, x + float(c) * s - e, y + float(r) * s * 1.1f - e, float(end - c) * s + 2 * e, s * 1.1f + 2 * e, 0, 0, 1, 1, alpha,
                                shadow ? 0x2A1804 : k == 'g' ? 0xFFD54A : k == 'r' ? 0xD8303A : 0xC98A1C);
            c = end;
        }
    };
    runs(true); runs(false);
}

void Painter::Crest(int crest, float x, float y, float size, float alpha) {
    Image(kArtCrests, x, y, 184, 184, float(crest % 2 * 184), float(crest / 2 * 184), size / 184, size / 184, alpha);
}

} // namespace FfccOnline
#endif
