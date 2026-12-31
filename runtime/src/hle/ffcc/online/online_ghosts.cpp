#include "online_ghosts.h"

#include "../ffcc_smooth.h"
#include "../ffcc_wide.h"
#include "online_draw.h"
#include "online_map.h"
#include "online_people.h"
#include "online_share.h"

#include "abi_bridge.h"
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <optional>

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccOnline {
namespace GhostCode {

using Mem = ::Memory;

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec3 operator-(const Vec3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec3 operator*(float f) const { return {x * f, y * f, z * f}; }
};
float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Cross(const Vec3& a, const Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }
Vec3 Unit(const Vec3& a) { const float l = Length(a); return l > 0 ? a * (1 / l) : a; }

// The places on the map (world.cft): the stop's number, the scenes one gets to from there, where a cart stops, and which of the map's objects is the picture that stands there (0: none).
struct Site { int stop; const char* kind; Vec3 at; int picture; };
constexpr Site kSites[] = {
    {0, "village", {256.25f, 698.62f, 476.62f}, 8},
    {2, "river", {117.47f, 753.75f, 436.69f}, 9},
    {5, "stream", {-123.88f, 796.06f, 354.16f}, 0},
    {6, "port", {-30.38f, 731.62f, 487.25f}, 10},
    {7, "gob", {13.05f, 853.0f, 213.17f}, 31},
    {10, "stream", {-404.78f, 737.74f, 253.3f}, 0},
    {12, "weapon", {-568.44f, 650.81f, 161.03f}, 12},
    {18, "weapon", {-586.62f, 650.0f, 74.78f}, 12},
    {19, "weapon", {-612.56f, 611.25f, 153.69f}, 12},
    {13, "port", {-661.66f, 521.04f, 250.44f}, 14},
    {15, "stream", {-710.62f, 514.38f, -52.48f}, 0},
    {16, "mine", {-588.94f, 650.19f, -112.48f}, 13},
    {17, "kinoko", {-519.69f, 634.69f, 317.56f}, 11},
    {20, "stream", {-737.19f, 325.12f, -350.96f}, 0},
    {22, "castle", {-732.81f, 146.28f, -455.34f}, 15},
    {23, "ruin", {-618.56f, 185.81f, -612.25f}, 16},
    {25, "stream", {-808.55f, -7.04f, -340.16f}, 0},
    {26, "gigas", {-824.5f, 159.75f, -270.53f}, 17},
    {30, "stream", {-813.72f, -247.72f, -262.27f}, 0},
    {32, "magic", {-680.69f, -519.56f, -183.23f}, 19},
    {33, "water", {-871.23f, -248.63f, -66.02f}, 18},
    {40, "port", {-688.88f, 330.28f, 434.81f}, 20},
    {42, "farm", {-748.75f, 206.08f, 408.69f}, 21},
    {43, "cave", {-567.14f, 243.27f, 626.6f}, 22},
    {45, "stream", {-663.56f, -40.71f, 569.19f}, 0},
    {46, "fort", {-752.69f, 6.62f, 453.19f}, 23},
    {50, "stream", {-571.8f, -273.08f, 610.03f}, 0},
    {52, "swamp", {-432.88f, -329.67f, 690.06f}, 24},
    {54, "city", {-452.66f, -588.62f, 467.81f}, 25},
    {56, "stream", {-119.43f, -762.27f, 421.87f}, 0},
    {60, "stream", {-30.29f, -876.44f, 49.95f}, 0},
    {62, "magmell", {196.55f, -844.17f, 80.54f}, 29},
    {63, "meteo", {19.84f, -873.44f, -213.17f}, 30},
    {80, "thief", {832.31f, -351.19f, -47.75f}, 27},
    {81, "desert", {805.0f, -399.38f, 85.98f}, 28},
    {73, "lava", {453.22f, 93.66f, 745.94f}, 26},
};
constexpr int kSiteCount = int(std::size(kSites));

// What the game calls the places in the preview (CMenuPcs, the world map's part).
constexpr const char* kPlaces[] = {"river", "gob", "mine", "kinoko", "ruin", "gigas", "lava", "fort", "cave", "water", "desert", "swamp", "city", "meteo", "",
                                   "village", "weapon", "castle", "magic", "farm", "thief", "port", "port", "stream", "magmell"};
constexpr uint32_t kMenuPcs = 0x802EA1C0u, kPlaceNo = kMenuPcs + 7, kBubbleType = kMenuPcs + 8, kBubbleShown = kMenuPcs + 9;
constexpr uint32_t kBubbleIcons = kMenuPcs + 0x1A, kBubbleX = kMenuPcs + 0x1C, kBubbleY = kMenuPcs + 0x1E;

constexpr uint32_t kMapPcs = 0x802685E0u, kHitNear = 0x800B8FE0u, kHitPosition = 0x800B8FB0u;
constexpr uint32_t kLines = 0x80299F60u + 0x1BDC, kLineSize = 0x34 + 64 * 12 + 63 * 32 + 4, kLinePoints = 0x34, kLineCount = 0x18;      // CFlatRuntime2::m_debugLines, CLine<64>: the roads
constexpr uint32_t kObjectHandle = 0xF8, kObjectMask = 0x1C4, kHandleFlags = 8, kHandleShade = 0x11C;
constexpr float kSlotGap = 15, kRoadGap = 10, kStopGap = 14, kPictureGap = 9, kNameSize = 0.45f, kNameLine = 10;
constexpr uint32_t kMapObjects = 0x80245764u + 0x954, kMapObjectSize = 0xF0;                                                            // CMapMng::m_mapObjArray

struct Ghost {
    std::string door, name, motion;
    uint32_t body = 0;
    bool ship = false, broken = false, placed = false;
    Vec3 at, ahead;                                       // ahead: the way it looks
    float speed = 0, alpha = 0, frame = 0;
    int site = -1;
    bool parked = false;
    Vec3 slot;
    bool visible = false, wasVisible = false;
    float x = 0, y = 0, wasX = 0, wasY = 0;                // its name in the picture
    uint32_t posedAt = 0;
    bool seen = false;
};
struct Places { bool known = false; Vec3 middle; std::vector<Vec3> slots; };

std::vector<std::unique_ptr<Ghost>> g_ghosts;
std::array<Places, kSiteCount> g_places;
float g_roads = 0;                                        // tells one part of the map from another
bool g_open = false;                                      // the map is in view, without a menu over it

float GetF(uint32_t a) { const uint32_t v = Mem::Read32(a); float f; std::memcpy(&f, &v, 4); return f; }
void PutF(uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); Mem::Write32(a, v); }
std::string KindOf(const std::string& scene) { return scene.substr(0, scene.find('_')); }

// The ground under a point: the way the game puts its own cart on the globe (CGObject::bgWorldCollision).
std::optional<Vec3> Ground(CpuContext* ctx, const Vec3& p, uint32_t mask) {
    const Vec3 from = Unit(p) * 1000, way = from * -0.16f;
    const uint32_t at = Scratch() + 0x5200;
    PutF(at, from.x); PutF(at + 4, from.y); PutF(at + 8, from.z);
    PutF(at + 16, way.x); PutF(at + 20, way.y); PutF(at + 24, way.z);
    ctx->fpr[1].d = 0;
    if (!GameCall(ctx, kHitNear, kMapPcs, at, at + 16, mask)) return std::nullopt;
    GameCall(ctx, kHitPosition, kMapPcs, at);
    return Vec3{GetF(at), GetF(at + 4), GetF(at + 8)};
}

float FromRoads(const Vec3& p) {                          // of this part of the map
    float best = 1e9f;
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t line = kLines + i * kLineSize, count = std::min<uint32_t>(Mem::Read32(line + kLineCount), 64);
        Vec3 before;
        for (uint32_t k = 0; k < count; ++k) {
            const uint32_t q = line + kLinePoints + k * 12;
            const Vec3 now{GetF(q), GetF(q + 4), GetF(q + 8)};
            if (k) {
                const Vec3 way = now - before;
                const float all = Dot(way, way), t = all > 0 ? std::clamp(Dot(p - before, way) / all, 0.0f, 1.0f) : 0;
                best = std::min(best, Length(p - before - way * t));
            }
            before = now;
        }
    }
    return best;
}

// The picture of a place: two quads, one of them its shadow. The other stands on its base line and leans away from the camera.
struct Picture { Vec3 left, right, back; };
std::optional<Picture> PictureOf(int object) {
    const uint32_t mesh = Mem::Read32(kMapObjects + uint32_t(object) * kMapObjectSize + 0xC);
    if (!object || mesh < 0x80000000u || mesh >= 0x81800000u || Mem::Read16(mesh) < 8) return std::nullopt;
    std::optional<Picture> best;
    float tallest = 30;
    for (uint32_t quad = 0; quad < 2; ++quad) {
        std::array<Vec3, 4> p;
        for (uint32_t k = 0; k < 4; ++k) { const uint32_t a = Mem::Read32(mesh + 0x2C) + (quad * 4 + k) * 12; p[k] = {GetF(a), GetF(a + 4), GetF(a + 8)}; }
        std::sort(p.begin(), p.end(), [](const Vec3& a, const Vec3& b) { return Length(a) < Length(b); });
        const float tall = (Length(p[2]) + Length(p[3]) - Length(p[0]) - Length(p[1])) / 2;
        if (tall < tallest) continue;
        tallest = tall;
        const Vec3 up = Unit(p[0] + p[1]), base = p[1] - p[0], lean = p[2] + p[3] - p[0] - p[1];
        Vec3 back = Unit(Cross(up, base));
        if (Dot(back, lean) < 0) back = back * -1;
        best = Picture{p[0], p[1], back};
    }
    return best;
}

// Where carts wait at a place: off the road, in front of its picture and beside it. Through the picture or behind it they would be cut off.
Places& PlacesAt(CpuContext* ctx, int site, uint32_t mask) {
    Places& places = g_places[size_t(site)];
    if (std::exchange(places.known, true)) return places;
    const Site& s = kSites[site];
    const std::optional<Picture> picture = PictureOf(s.picture);
    places.middle = picture ? (picture->left + picture->right) * 0.5f : s.at;
    const Vec3 up = Unit(places.middle), front = picture ? picture->back * -1 : Unit(Cross(up, {0, 1, 0})), side = Cross(up, front);
    const float half = picture ? Length(picture->right - picture->left) / 2 : 0;
    for (const bool level : {true, false})                // level with the stop first: lower is often water, higher a slope
    for (float far = picture ? half * 0.6f + 8 : 20; far < half + 50; far += kSlotGap) {
        const float step = kSlotGap / far / 3;
        for (float a = 0; a < 3.14f && places.slots.size() < 24; a += step) for (const float turn : {a, -a}) {
            const float before = std::cos(turn) * far, beside = std::sin(turn) * far;
            if (picture && before < kPictureGap && std::abs(beside) < half + kPictureGap) continue;
            const std::optional<Vec3> p = Ground(ctx, places.middle + front * before + side * beside, mask);
            const float higher = p ? Length(*p) - Length(s.at) : 0;
            if (!p || higher > (level ? 5 : 14) || higher < (level ? -2 : -14) || FromRoads(*p) < kRoadGap) continue;
            if (std::any_of(std::begin(kSites), std::end(kSites), [&](const Site& o) { return Length(o.at - *p) < kStopGap; })) continue;
            if (std::any_of(places.slots.begin(), places.slots.end(), [&](const Vec3& o) { return Length(o - *p) < kSlotGap; })) continue;
            places.slots.push_back(*p);
        }
    }
    return places;
}

int SiteOf(const Journeying& j) {
    if (j.scene.empty()) {
        if (j.cart.ship || j.cart.stop < 0) return -1;
        for (int i = 0; i < kSiteCount; ++i) if (kSites[i].stop == j.cart.stop) return i;
        return -1;
    }
    const std::string kind = j.scene.rfind("last_", 0) == 0 ? "meteo" : KindOf(j.scene);
    int best = -1;
    float least = 1e9f;
    for (int i = 0; i < kSiteCount; ++i) if (kind == kSites[i].kind) {          // some have more than one stop: the one they came to
        const float far = j.seen ? Length(kSites[i].at - Vec3{j.cart.x, j.cart.y, j.cart.z}) : float(i);
        if (far < least) { least = far; best = i; }
    }
    return best;
}

// The game's angle for an object on the globe (CGObject::CalcSphereNearPos): from the way that leads away from the pole.
Vec3 Ahead(const Vec3& at, float turn) {
    const Vec3 up = Unit(at), side = Unit(Cross(up, {0, 1, 0})), zero = Unit(Cross(up, side));
    return zero * std::cos(turn) + Cross(up, zero) * std::sin(turn);
}

// Which scenes a preview stands for. Two ports have scenes of their own, and so have the last two miasma streams.
bool ShownAs(uint8_t place, int stop, const std::string& scene) {
    const std::string kind = scene.rfind("last_", 0) == 0 ? "meteo" : KindOf(scene);
    if (kind != kPlaces[place]) return false;
    if (kind == "port") return (scene == "port_1") == (place == 22);
    if (kind == "stream") return (scene == "stream_1") == (stop == 56 || stop == 60);
    return true;
}

void Take(const Journeys& all) {
    for (auto& g : g_ghosts) g->seen = false;
    for (const Journeying& j : all.others) {
        auto it = std::find_if(g_ghosts.begin(), g_ghosts.end(), [&](const auto& g) { return g->door == j.door; });
        if (it == g_ghosts.end()) { it = g_ghosts.insert(it, std::make_unique<Ghost>()); (*it)->door = j.door; }
        Ghost& g = **it;
        g.seen = true; g.name = j.name;
    }
}

void Move(CpuContext* ctx, Ghost& g, const Journeying& j, uint32_t mask) {
    const int site = SiteOf(j);
    if (site < 0 && !j.seen) { g.placed = false; return; }
    Vec3 goal{j.cart.x, j.cart.y, j.cart.z}, look = j.seen ? Ahead(goal, j.cart.turn) : Vec3{};
    if (site != g.site) { g.site = site; g.parked = false; }
    if (site >= 0) {
        const Places& places = PlacesAt(ctx, site, mask);
        if (!g.parked) for (const Vec3& slot : places.slots)
            if (std::none_of(g_ghosts.begin(), g_ghosts.end(), [&](const auto& o) { return o->parked && Length(o->slot - slot) < kSlotGap - 1; })) { g.slot = slot; g.parked = true; break; }
        if (!g.parked) { g.placed = false; return; }         // more than there is room for
        goal = g.slot;
        look = places.middle - goal;
    }
    const bool ship = j.cart.ship && site < 0;
    if (!g.placed || Length(goal - g.at) > 150 || ship != g.ship) {
        g.placed = true; g.at = goal; g.ahead = look; g.speed = g.alpha = 0;
        if (ship != g.ship) { g.ship = ship; g.broken = false; FigureDrop(ctx, g.body); g.motion.clear(); }
    }
    const Vec3 way = goal - g.at;
    const float far = Length(way);
    g.speed += (std::min(far * 0.15f, 8.0f) - g.speed) * 0.3f;
    if (far > 0.2f) {
        g.at = g.at + way * std::min(1.0f, g.speed / far);
        if (!g.ship) if (const std::optional<Vec3> p = Ground(ctx, g.at, mask)) g.at = *p;
        if (far > 6) look = way;
    }
    const Vec3 up = Unit(g.at);
    look = Unit(look - up * Dot(look, up));
    if (Length(g.ahead) < 0.5f) g.ahead = look;
    const Vec3 side = Cross(up, g.ahead);
    const float turn = std::atan2(Dot(look, side), Dot(look, g.ahead)), by = std::clamp(turn * 0.2f, -0.2f, 0.2f);
    g.ahead = g.ahead * std::cos(by) + side * std::sin(by);
    g.ahead = Unit(g.ahead - up * Dot(g.ahead, up));
}

void Tests(CpuContext* ctx, uint32_t mask) {              // WIICOMPILED_MAP_DO=<file> with orders: node <stop>, ground <x y z>
    static const char* const file = std::getenv("WIICOMPILED_MAP_DO");
    if (!file) return;
    std::ifstream in(file);
    if (!in) return;
    std::string what;
    while (in >> what) {
        int n = 0;
        if (what == "node" && in >> n) MapTest(n);
        if (what == "view") {
            float view[12], proj[16];
            FigureLens(view, proj);
            auto& log = RT_LOG(RT_TAG_OS) << "test: view";
            for (const float f : view) log << ' ' << f;
            for (const float f : proj) log << ' ' << f;
            log << std::endl;
        }
        if (Vec3 p; what == "ground" && in >> p.x >> p.y >> p.z)
            if (const std::optional<Vec3> q = Ground(ctx, p, mask)) RT_LOG(RT_TAG_OS) << "test: ground " << q->x << ' ' << q->y << ' ' << q->z << " height " << Length(*q) << " from roads " << FromRoads(*q) << std::endl;
    }
    in.close();
    std::remove(file);
}

} // namespace GhostCode

void GhostsGone(CpuContext* ctx) {
    using namespace GhostCode;
    for (auto& g : g_ghosts) FigureDrop(ctx, g->body);
    g_ghosts.clear();
    g_places = {};
    g_open = false;
}

void GhostsFrame(CpuContext* ctx, uint32_t cart, bool map) {
    using namespace GhostCode;
    g_open = map && cart;
    const uint32_t handle = cart ? Mem::Read32(cart + kObjectHandle) : 0;
    Tests(ctx, cart ? Mem::Read32(cart + kObjectMask) : 0);
    if (handle < 0x80000000u) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x400;
    const uint32_t mask = Mem::Read32(cart + kObjectMask);
    float roads = 0;
    for (uint32_t i = 0; i < 16; ++i) roads += GetF(kLines + i * kLineSize) * float(i + 1) + float(Mem::Read32(kLines + i * kLineSize + kLineCount));
    if (std::exchange(g_roads, roads) != roads) { g_places = {}; for (auto& g : g_ghosts) g->parked = false; }
    const Journeys all = OnTheirWay();
    Take(all);
    float view[12], proj[16];
    FigureLens(view, proj);
    const Vec3 globe{view[3], view[7], view[11]};
    std::vector<Figure> figures;
    bool busy = false;                                    // one model from disc per frame
    for (auto it = g_ghosts.begin(); it != g_ghosts.end();) {
        Ghost& g = **it;
        const auto j = std::find_if(all.others.begin(), all.others.end(), [&](const Journeying& o) { return o.door == g.door; });
        if (j != all.others.end()) Move(ctx, g, *j, mask);
        g.alpha += std::clamp((g.seen && g.placed ? 0.55f : 0.0f) - g.alpha, -0.04f, 0.04f);
        if (!g.seen && g.alpha <= 0) { FigureDrop(ctx, g.body); it = g_ghosts.erase(it); continue; }
        ++it;
        if (!g.body && !g.broken && !busy && g.placed) {
            busy = true;
            const int number = g.ship ? 16 : 2;
            g.body = FigureLoad(ctx, 3, number);
            g.broken = !g.body || !FigureMotion(ctx, g.body, 0, "stand", 3, number) || !FigureMotion(ctx, g.body, 1, "walk", 3, number);
            if (g.broken) FigureDrop(ctx, g.body);
        }
        g.wasX = g.x; g.wasY = g.y; g.wasVisible = g.visible; g.visible = false; g.posedAt = FfccSmooth::Tick();
        if (!g.body) continue;
        const float size = g.ship ? 0.6f : 0.4f;
        const Vec3 up = Unit(g.at), side = Cross(up, g.ahead), top = g.at + up * (g.ship ? 18.0f : 13.0f);
        Figure f;
        f.body = g.body;
        const Vec3 columns[4] = {side * size, up * size, g.ahead * size, g.at};
        for (int c = 0; c < 4; ++c) { f.matrix[c] = columns[c].x; f.matrix[4 + c] = columns[c].y; f.matrix[8 + c] = columns[c].z; }
        f.motion = g.speed > 0.6f ? 1 : 0;
        g.frame += 1;
        f.frame = &g.frame;
        f.alpha = g.alpha;
        float depth = 0;
        const bool front = FigureOnScreen(top.x, top.y, top.z, g.x, g.y, depth);
        const Vec3 eye{view[0] * g.at.x + view[1] * g.at.y + view[2] * g.at.z, view[4] * g.at.x + view[5] * g.at.y + view[6] * g.at.z, view[8] * g.at.x + view[9] * g.at.y + view[10] * g.at.z};
        g.visible = front && g.alpha > 0.01f && Dot(eye, eye + globe) < 0;             // on our side of the globe
        g.visible = g.visible && std::abs(g.x - 320) < 320 * FfccWide::Factor() + 60 && g.y > -60 && g.y < 508;
        f.visible = g.visible; f.depth = depth;
        figures.push_back(f);
    }
    FiguresPose(ctx, figures, Mem::Read32(handle + kHandleFlags), GetF(handle + kHandleShade));
    *ctx = *registers;
}

void GhostsDraw(CpuContext* ctx) {
    using namespace GhostCode;
    if (!g_open) return;
    const bool bubble = Mem::Read8(kBubbleShown) == 1;
    const float left = float(int16_t(Mem::Read16(kBubbleX))), top = float(int16_t(Mem::Read16(kBubbleY)));
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);
    struct Label { const Ghost* ghost; float x, y, half; };
    std::vector<Label> labels;
    for (const auto& g : g_ghosts) if (g->visible) {
        const bool goes = FfccSmooth::Drawing() && !FfccSmooth::Cut() && g->posedAt == FfccSmooth::Tick() && g->wasVisible && std::hypot(g->x - g->wasX, g->y - g->wasY) < 60;
        const float back = goes ? 1 - FfccSmooth::Part() : 0, x = g->x - (g->x - g->wasX) * back, y = g->y - (g->y - g->wasY) * back;
        if (bubble && x > left - 20 && x < left + 260 && y > top - 10 && y < top + 160) continue;
        labels.push_back({g.get(), x, y - 9, p.Width(g->name, kNameSize) / 2 + 2});
    }
    // Side by side in a place there is no room for all the names: the ones further back move up.
    std::sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.ghost->y != b.ghost->y ? a.ghost->y > b.ghost->y : a.ghost->door < b.ghost->door; });
    for (size_t i = 0; i < labels.size(); ++i) {
        Label& l = labels[i];
        for (size_t k = 0; k < i;) if (std::abs(l.x - labels[k].x) < l.half + labels[k].half && std::abs(l.y - labels[k].y) < kNameLine) { l.y = labels[k].y - kNameLine; k = 0; } else ++k;
        p.Centered(l.x, l.y, l.ghost->name, kCream, kNameSize, std::min(1.0f, l.ghost->alpha * 1.7f));
    }
}

void GhostsPlace(CpuContext* ctx) {
    using namespace GhostCode;
    const uint8_t place = Mem::Read8(kPlaceNo);
    if (Mem::Read8(kBubbleShown) != 1 || place >= std::size(kPlaces) || !Look().connected) return;
    const float left = float(int16_t(Mem::Read16(kBubbleX))), top = float(int16_t(Mem::Read16(kBubbleY)));
    const Journeys all = OnTheirWay();
    int players = 0;
    const std::optional<Cart> here = MapCart();
    for (const auto& [scene, n] : all.players) if (ShownAs(place, here ? here->stop : -1, scene)) players += n;
    const uint8_t type = Mem::Read8(kBubbleType);
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);
    const float y = top + ((Mem::Read16(kBubbleIcons) & 0x3F0) ? (type >= 2 ? 36.0f : 29.0f) : (type >= 2 ? 64.0f : 48.0f));
    p.Line(left + 120, y, players == 0 ? "No players here" : players == 1 ? "1 player here" : std::to_string(players) + " players here", players ? kGold : kCream, 0.6f, 0.5f, players ? 1.0f : 0.75f);
}

} // namespace FfccOnline

// CMenuPcs::DrawFukidashi: the preview of a place. Whatever menu opens over the map covers it, and what we write into it.
extern "C" void func_800F4B24(CpuContext* ctx);
bool FfccOnlineTravelling();
extern "C" void online_preview_800f4b24(CpuContext* ctx) {
    func_800F4B24(ctx);
    if (!FfccOnlineTravelling()) return;
    const auto registers = std::make_unique<CpuContext>(*ctx);
    ctx->gpr[1] -= 0x100;
    FfccOnline::GhostsPlace(ctx);
    *ctx = *registers;
}
REGISTER_NATIVE_FUNCTION_AS(0x800F4B24, online_preview_800f4b24, "online_preview_800f4b24");
#endif // RECOMP_PROJECT_FFCC
