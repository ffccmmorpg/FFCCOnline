// Drawing with the game's own menu code: same font, artwork and 640x448 space as its menus.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct CpuContext;

namespace FfccOnline {

// Slots of CMenuPcs::m_textures while the title / world map set is loaded (wm_menu.cpp).
enum Art : int {
#if FFCC_JAPAN                          // one picture less among the common ones, and one less before the faces
    kArtHand = 0, kArtLeaf = 24, kArtHelpBar = 30, kArtTaken = 34, kArtArrow = 42, kArtWindow = 43, kArtCrests = 48, kArtParty = 49,
    kArtFaces = 53, kArtCrystal = 55, kArtFrames = 56, kArtCurl = 57, kArtGlow = 59,
#else
    kArtHand = 0, kArtLeaf = 25, kArtHelpBar = 31, kArtTaken = 35, kArtArrow = 43, kArtWindow = 44, kArtCrests = 49, kArtParty = 50,
    kArtFaces = 55, kArtCrystal = 57, kArtFrames = 58, kArtCurl = 59, kArtGlow = 61,
#endif
};
enum Tint : int { kGold = 6, kCream = 7, kGrey = 8, kBright = 0x17 };

class Painter {
public:
    explicit Painter(CpuContext* ctx);
    void Image(int slot, float x, float y, float w, float h, float u, float v, float sx = 1, float sy = 1, float alpha = 1,
               uint32_t rgb = 0xFFFFFF, int flags = 0);
    // A part of a picture of our own (a CTexture in the console's memory), in any size.
    void Picture(uint32_t texture, float x, float y, float w, float h, float u, float v, float pw, float ph, float alpha = 1, uint32_t rgb = 0xFFFFFF, int flags = 0);
    void Shade(float x, float y, float w, float h, float alpha);
    void Text(float x, float y, const std::string& text, int tint = kCream, float scale = 1, float alpha = 1);
    void Centered(float x, float y, const std::string& text, int tint = kCream, float scale = 1, float alpha = 1);
    // Its capitals have their middle at cy. side: x is its left end 0, middle 0.5, right end 1.
    void Line(float x, float cy, const std::string& text, int tint = kCream, float scale = 1, float side = 0, float alpha = 1);
    float Width(const std::string& text, float scale = 1);
    std::vector<std::string> Wrap(const std::string& text, float width, float scale = 1);

    void Title(const std::string& text);
    void Panel(float x, float y, float w, float h);      // the ornate parchment
    void Window(float x, float y, float w, float h);     // the framed window of the memory card messages
    void Plaque(float cx, float cy, float w, bool lit, const std::string& text);
    void Help(const std::string& text, bool left = false);       // left: there is something at the right
    void Glow(float x, float y, float w, float h);
    void Hand(float x, float cy);                        // points at that height
    void Face(int tribe, int gender, int look, float x, float y, float size, float alpha = 1);
    void Crown(float x, float y, float width, float alpha = 1);      // our own drawing
    void Crest(int crest, float x, float y, float size, float alpha = 1);

    void Ready();                                        // the menus' own drawing state, which text changes: for what the game draws next

private:
    CpuContext* m_ctx;
    bool m_afterText = true;
};

// Calling the game's functions.
uint32_t Scratch();                                      // guest memory the game never touches
void PutString(uint32_t addr, const std::string& text, size_t size);
uint32_t GameCall(CpuContext* ctx, uint32_t target, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0, uint32_t e = 0);
void PlaySound(CpuContext* ctx, int id);                 // 1 move, 2 decide, 3 cancel, 4 refused, 11 confirm

} // namespace FfccOnline
