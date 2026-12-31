// Part of ffcc_smooth.cpp: where everything is between two game frames. Offsets: FFCC-Decomp, include/ffcc.
namespace SmoothImpl {
constexpr uint32_t kCamera = 0x802687A8u, kCharaPcs = 0x802E9964u, kChara = 0x802E78E0u, kFlat = 0x80299F60u;
constexpr uint32_t kObjectRoot = 0x8CC, kMap = 0x80245764u, kLights = 0x80268F88u, kParts = 0x80275EE8u + 0x2A18, kPartCamera = 0x80275CA0u;

float g_part = 1;                                     // 0: the game frame before, 1: this one

void Pose(CpuContext* ctx) { const uint32_t model = ctx->gpr[3]; func_80071B64(ctx); FfccOnline::LooksFit(model); }

uint32_t Big32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float AsFloat(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
bool In(uint32_t a, uint32_t size = 4) { return (a & 3) == 0 && ((a >= kRam + 0x3000 && a < kRam + kRamSize - size) || (a >= kHigh && InHigh(a, size))); }
uint32_t Now(uint32_t a) { return Big32(&g_now[At(a)]); }
uint32_t Was(uint32_t a) { return Big32(&g_before[At(a)]); }
uint32_t Now16(uint32_t a) { return uint32_t(g_now[At(a)]) << 8 | g_now[At(a) + 1]; }
uint32_t Was16(uint32_t a) { return uint32_t(g_before[At(a)]) << 8 | g_before[At(a) + 1]; }
uint8_t Now8(uint32_t a) { return g_now[At(a)]; }
float NowF(uint32_t a) { return AsFloat(Now(a)); }
float WasF(uint32_t a) { return AsFloat(Was(a)); }
void Put(uint32_t a, float f) { ::Memory::WriteFloat32(a, f); }
bool Same(uint32_t a, uint32_t size) { return std::memcmp(&g_now[At(a)], &g_before[At(a)], size) == 0; }
float Mix(float a, float b) { return a + (b - a) * g_part; }

// A word that is a plain float in both game frames. Pointers, counters and small whole numbers never look like one.
bool Plain(uint32_t v) { const uint32_t e = v >> 23 & 0xFF; return v == 0 || v == 0x80000000u || (e > 90 && e < 150); }

struct V3 { float x, y, z; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V3 a) { return std::sqrt(Dot(a, a)); }

struct Mtx34 { float m[3][4]; };
V3 Column(const Mtx34& a, int c) { return {a.m[0][c], a.m[1][c], a.m[2][c]}; }
void SetColumn(Mtx34& a, int c, V3 v) { a.m[0][c] = v.x; a.m[1][c] = v.y; a.m[2][c] = v.z; }
Mtx34 Load(const Snapshot& from, uint32_t at) { Mtx34 r; for (int i = 0; i < 12; ++i) r.m[i / 4][i % 4] = AsFloat(Big32(&from[At(at) + uint32_t(i) * 4])); return r; }
Mtx34 LoadLive(uint32_t at) { Mtx34 r; for (int i = 0; i < 12; ++i) r.m[i / 4][i % 4] = ::Memory::ReadFloat32(at + uint32_t(i) * 4); return r; }
void Store(uint32_t at, const Mtx34& a) { for (int i = 0; i < 12; ++i) Put(at + uint32_t(i) * 4, a.m[i / 4][i % 4]); }
V3 Turn(const Mtx34& a, V3 v) { return Column(a, 0) * v.x + Column(a, 1) * v.y + Column(a, 2) * v.z; }
V3 Apply(const Mtx34& a, V3 v) { return Turn(a, v) + Column(a, 3); }
Mtx34 Join(const Mtx34& a, const Mtx34& b) { Mtx34 r; for (int c = 0; c < 3; ++c) SetColumn(r, c, Turn(a, Column(b, c))); SetColumn(r, 3, Apply(a, Column(b, 3))); return r; }
bool Inverse(const Mtx34& a, Mtx34& r) {
    const V3 x = Column(a, 0), y = Column(a, 1), z = Column(a, 2), yz = Cross(y, z), zx = Cross(z, x), xy = Cross(x, y);
    const float d = Dot(x, yz);
    if (!(std::fabs(d) > 1e-12f)) return false;
    const V3 rows[3] = {yz * (1 / d), zx * (1 / d), xy * (1 / d)}, t = Column(a, 3);
    for (int i = 0; i < 3; ++i) { r.m[i][0] = rows[i].x; r.m[i][1] = rows[i].y; r.m[i][2] = rows[i].z; r.m[i][3] = -Dot(rows[i], t); }
    return true;
}

// Turns and grows from a to b along the shortest way; the place goes straight.
Mtx34 Between(const Mtx34& a, const Mtx34& b, float part) {
    Mtx34 r = b;
    V3 ax[3], bx[3]; float as[3], bs[3];
    bool square = true;
    for (int c = 0; c < 3; ++c) {
        ax[c] = Column(a, c); bx[c] = Column(b, c); as[c] = Length(ax[c]); bs[c] = Length(bx[c]);
        if (!(as[c] > 1e-6f) || !(bs[c] > 1e-6f)) square = false; else { ax[c] = ax[c] * (1 / as[c]); bx[c] = bx[c] * (1 / bs[c]); }
    }
    if (square) for (int c = 0; c < 3; ++c) if (std::fabs(Dot(ax[c], ax[(c + 1) % 3])) > 0.05f || std::fabs(Dot(bx[c], bx[(c + 1) % 3])) > 0.05f) square = false;
    // The turn from a to b, about one axis.
    if (square) {
        float d[3][3];                                // b * transposed a
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
            d[i][j] = 0;
            for (int c = 0; c < 3; ++c) d[i][j] += (i == 0 ? bx[c].x : i == 1 ? bx[c].y : bx[c].z) * (j == 0 ? ax[c].x : j == 1 ? ax[c].y : ax[c].z);
        }
        const V3 w{d[2][1] - d[1][2], d[0][2] - d[2][0], d[1][0] - d[0][1]};
        const float s = Length(w) / 2, cosine = (d[0][0] + d[1][1] + d[2][2] - 1) / 2, angle = std::atan2(s, cosine);
        if (s > 1e-6f && angle < 2.8f) {
            const V3 axis = w * (0.5f / s);
            const float si = std::sin(angle * part), co = std::cos(angle * part);
            for (int c = 0; c < 3; ++c) SetColumn(r, c, (ax[c] * co + Cross(axis, ax[c]) * si + axis * (Dot(axis, ax[c]) * (1 - co))) * (as[c] + (bs[c] - as[c]) * part));
        } else for (int c = 0; c < 3; ++c) SetColumn(r, c, bx[c] * (as[c] + (bs[c] - as[c]) * part));
    } else for (int c = 0; c < 3; ++c) SetColumn(r, c, Column(a, c) + (Column(b, c) - Column(a, c)) * part);
    SetColumn(r, 3, Column(a, 3) + (Column(b, 3) - Column(a, 3)) * part);
    return r;
}
void MixFloats(uint32_t at, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i, at += 4) {
        const uint32_t a = Was(at), b = Now(at);
        if (a != b && Plain(a) && Plain(b)) Put(at, Mix(AsFloat(a), AsFloat(b)));
    }
}
void MixMatrix(uint32_t at) { if (!Same(at, 48)) Store(at, Between(Load(g_before, at), Load(g_now, at), g_part)); }

// ---- the camera, in play and in cutscenes
bool g_cut = false;                                   // it jumped to another place: no way between
uint32_t g_cameraTick = 0;                            // when it was last looked at
Mtx34 g_view, g_viewWas, g_viewNow, g_placeWas, g_placeNow;        // world to view; view to world
bool g_viewKnown = false;

void LookAtCamera() {                                 // once per game frame
    g_viewWas = Load(g_before, kCamera + 4); g_viewNow = Load(g_now, kCamera + 4);
    g_viewKnown = Inverse(g_viewWas, g_placeWas) && Inverse(g_viewNow, g_placeNow);
    static V3 aheadWas, movedWas; static float zoomedWas = 0, stepWas = 0;                        // the game frame before
    const bool first = g_cameraTick + 1 != g_tick;
    g_cameraTick = g_tick;
    if (first) { movedWas = {0, 0, 0}; zoomedWas = stepWas = 0; }
    if (!g_viewKnown) { g_cut = true; g_cameraTick = g_tick - 1; return; }
    const V3 a = Column(g_placeWas, 2), b = Column(g_placeNow, 2);
    const V3 lookAt{NowF(kCamera + 0xD4), NowF(kCamera + 0xD8), NowF(kCamera + 0xDC)};
    if (first) aheadWas = a;
    const auto angle = [](const V3& p, const V3& q) { return std::acos(std::clamp(Dot(p, q) / std::max(Length(p) * Length(q), 1e-6f), -1.0f, 1.0f)) * 57.3f; };
    const float distance = std::max(Length(Column(g_placeNow, 3) - lookAt), 10.0f);
    const float zoomed = NowF(kCamera + 0xFC) - WasF(kCamera + 0xFC);
    const V3 moved = Column(g_placeNow, 3) - Column(g_placeWas, 3);
    const float step = angle(a, b) + Length(moved) / distance * 57.3f + std::fabs(zoomed);
    // How far it is from where going on as before would have taken it. A fast pan goes on as before, a cut does not.
    const float along = Dot(aheadWas, a) / std::max(Dot(a, a), 1e-6f) * 2;
    const float off = angle(a * along - aheadWas, b) + Length(moved - movedWas) / distance * 57.3f + std::fabs(zoomed - zoomedWas);
    g_cut = step > 9 && (g_cut && !first ? std::min(step, off) > 25 : off > std::min(2 * stepWas + 4, 25.0f));
    aheadWas = a; movedWas = moved; zoomedWas = zoomed; stepWas = step;
    static const bool tell = std::getenv("WIICOMPILED_SMOOTH_CHECK") != nullptr;
    if (tell && step > 5) RT_LOGF(RT_TAG_GX, "smooth: camera %u step %.1f off %.1f%s\n", g_tick, step, off, g_cut ? " cut" : "");
}
void MoveCamera() {
    g_view = g_viewNow;
    if (g_cut) return;
    Inverse(Between(g_placeWas, g_placeNow, g_part), g_view);
    Store(kCamera + 4, g_view);
    MixMatrix(kCamera + 0x34); MixMatrix(kCamera + 0x64);
    MixFloats(kCamera + 0x94, 16 + 9);                // picture shape, place, target, direction
    MixFloats(kCamera + 0xFC, 4);
    MixFloats(kCamera + 0x10C, (0x434 - 0x10C) / 4);
    float turn = NowF(kCamera + 0xF8) - WasF(kCamera + 0xF8);
    turn -= std::round(turn / 6.2831853f) * 6.2831853f;
    Put(kCamera + 0xF8, WasF(kCamera + 0xF8) + turn * g_part);
}

// ---- characters and everything else with a model
struct Posed { uint32_t tick = 0, anim = 0; float start = 0, time = 0; };
struct Poses { Posed now, was; uint32_t drawn = 0, drawnBefore = 0; };
std::unordered_map<uint32_t, Poses> g_poses;          // by CChara::CModel: when and at which moment of its animation it was posed
uint32_t g_posing = 0;                                // the model being posed for a picture in between

void NotePose(uint32_t model) {
    Poses& p = g_poses[model];
    if (p.now.tick != g_tick) p.was = p.now;
    p.now = {g_tick, R32(model + 0xD0), ::Memory::ReadFloat32(model + 0xBC), ::Memory::ReadFloat32(model + 0xB4)};
}

void NoteDrawn(uint32_t handle) {                     // as in CCharaPcs::CHandle::draw
    const uint32_t model = R32(handle + 0x168), flags = R32(handle + 8);
    if (model == 0 || !(flags & 1) || (flags & 0x400000) || (::Memory::ReadFloat32(model + 0x9C) == 0 && !(flags & 0x80))) return;
    Poses& p = g_poses[model];
    if (p.drawn != g_tick) p.drawnBefore = p.drawn;
    p.drawn = g_tick;
}

struct Model { uint32_t at, data, nodes, count; };
bool Known(uint32_t m, Model& out) {                  // the same model in both game frames
    if (!In(m, 0x124)) return false;
    out = {m, Now(m + 0xA4), Now(m + 0xA8), 0};
    if (Was(m + 0xA4) != out.data || Was(m + 0xA8) != out.nodes || !In(out.data, 0x40) || !In(out.nodes)) return false;
    out.count = Now(out.data + 8);
    return out.count > 0 && out.count < 512 && In(out.nodes, out.count * 0xC0);
}
constexpr float kFar = 40;                            // further than this in one game frame: put there, not moved

void Skin(CpuContext* ctx, const Model& m) {          // over the vertices the game made for this game frame
    const uint32_t meshes = Now(m.at + 0xAC), n = Now(m.data + 0xC), one = Now(kChara + 0x2068);
    if (!In(meshes, 0x14) || n > 256) return;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t mesh = meshes + i * 0x14, data = Now(mesh + 8), made = Now(mesh + 0xC);
        if (!In(data, 0x60) || Now(data + 0x54) == 0) continue;
        if (made >= kHigh) {                          // a friend, or somebody in a menu: in a pool of their own
            if (!In(made)) return;
            const uint32_t buffer = kChara + 0x2064 + (Now(kChara + 0x2060) & 1) * 8, before[2] = {R32(buffer), R32(buffer + 4)};
            ::Memory::Write32(buffer, 0); ::Memory::Write32(buffer + 4, made);
            ctx->gpr[3] = m.at;
            func_800722F4(ctx);
            ::Memory::Write32(buffer, before[0]); ::Memory::Write32(buffer + 4, before[1]);
            return;
        }
        const uint32_t buffer = kChara + 0x2064 + (made >= one && made < one + 0x58000 ? 0 : 8), base = Now(buffer + 4);
        if (made < base || made >= base + 0x58000) return;
        ::Memory::Write32(buffer, made - base);
        ctx->gpr[3] = m.at;
        func_800722F4(ctx);
        return;
    }
}

bool PoseModel(CpuContext* ctx, uint32_t at) {
    Model m;
    if (!Known(at, m)) return false;
    // It may stand still and fade nevertheless, like the wheel of the world map's menu.
    if (const float was = WasF(at + 0x9C), now = NowF(at + 0x9C); std::fabs(now - was) < 0.35f) Put(at + 0x9C, Mix(was, now));
    if ((Same(at + 0x38, 0x60) && Same(m.nodes, m.count * 0xC0))) return false;
    const auto found = g_poses.find(at);
    if (found == g_poses.end() || found->second.now.tick != g_tick) return false;
    const Posed &now = found->second.now, &was = found->second.was;
    if (was.tick + 1 != g_tick || Length(Column(Load(g_now, at + 0x68), 3) - Column(Load(g_before, at + 0x68), 3)) > kFar) return false;
    // Out of sight a game frame ago: it may not have had its size and place yet (what a goblin throws was as big as its model).
    if (found->second.drawn == g_tick && found->second.drawnBefore + 1 != g_tick) return false;
    MixMatrix(at + 0x38); MixMatrix(at + 0x68); MixMatrix(at + 8);
    MixFloats(at + 0x110, 4);
    if (Now(at + 0xEC) == 0) {                        // the animation itself, at this moment
        const bool same = now.anim == was.anim && now.start == was.start;
        const float step = now.time - was.time;
        const bool plays = same && std::fabs(step) < 8 && !(now.time == 0 && was.time != 0);
        Put(at + 0xB4, plays ? was.time + step * g_part : now.time);
        MixFloats(at + 0xDC, 2); MixFloats(at + 0x120, 1);
        const uint32_t left = Now16(at + 0xD8), all = Now16(at + 0xDA);
        if (all != 0 && all < 250 && (left != 0 || (Was16(at + 0xD8) == 1 && plays))) {      // from one animation into the next
            ::Memory::Write16(at + 0xD8, uint16_t(std::lround((float(left) + 1 - g_part) * 256)));
            ::Memory::Write16(at + 0xDA, uint16_t(all * 256));
        }
        ctx->gpr[3] = g_posing = at;
        Pose(ctx);
        g_posing = 0;
    } else for (uint32_t i = 0; i < m.count; ++i) MixMatrix(m.nodes + i * 0xC0 + 0x6C);
    return true;
}

// Hair and cloth swing by themselves once per game frame: on the way between its two places.
bool Swing(CpuContext* ctx) {
    if (g_posing == 0) return false;
    const uint32_t node = ctx->gpr[4];
    const Mtx34 live = LoadLive(node + 0x6C), a = Load(g_before, node + 0x6C), b = Load(g_now, node + 0x6C);
    Mtx34 r = Between(a, b, g_part);
    SetColumn(r, 3, Column(live, 3));
    Store(node + 0x6C, r);
    return true;
}

// Something held in a hand or fixed to a bone stays there: `part` keeps its place relative to the bone of `whole`.
void KeepOn(uint32_t part, uint32_t whole, uint32_t node) {
    Model p, w;
    if (!Known(part, p) || !Known(whole, w) || node >= w.count) return;
    const uint32_t bone = w.nodes + node * 0xC0 + 0x6C;
    const auto place = [&](auto&& load) { Mtx34 r = load(bone); SetColumn(r, 3, Column(r, 3) + Column(load(whole + 0x68), 3)); return r; };
    const auto item = [&](auto&& load) { Mtx34 r = load(part + 0x38); SetColumn(r, 3, Column(load(part + 0x68), 3)); return r; };
    const auto now = [](uint32_t a) { return Load(g_now, a); }; const auto before = [](uint32_t a) { return Load(g_before, a); };
    Mtx34 backNow, backWas;
    if (!Inverse(place(now), backNow) || !Inverse(place(before), backWas)) return;
    const Mtx34 r = Join(place(LoadLive), Between(Join(backWas, item(before)), Join(backNow, item(now)), g_part));
    Mtx34 turn = r; SetColumn(turn, 3, {0, 0, 0});
    Mtx34 shift{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}; SetColumn(shift, 3, Column(r, 3));
    Store(part + 0x38, turn); Store(part + 0x68, shift); Store(part + 8, r);
}
uint32_t ModelOf(uint32_t handle) { return In(handle, 0x190) ? Now(handle + 0x168) : 0; }

std::vector<uint32_t> g_moved;                        // the models posed for this picture

void MoveCharacters(CpuContext* ctx) {
    struct Held { uint32_t part, whole, node; };
    std::vector<Held> held;
    const uint32_t root = kFlat + kObjectRoot;
    int guard = 0;
    for (uint32_t o = Now(root + 0x24); In(o, 0x520) && o != root && ++guard < 2000; o = Now(o + 0x24)) {
        const uint8_t flags = Now8(o + 0x38);
        if (Now(o + 0x30) != Was(o + 0x30) || int16_t(Now16(o + 0x14)) < 0 || (flags & 0xC0) || !In(Now(o + 0x58))) continue;
        const uint32_t whole = ModelOf(Now(o + 0xF8));
        if (whole == 0 || Now(o + 0xF8) != Was(o + 0xF8)) continue;
        const V3 a{WasF(o + 0x15C), WasF(o + 0x160), WasF(o + 0x164)}, b{NowF(o + 0x15C), NowF(o + 0x160), NowF(o + 0x164)};
        if (!(Length(b - a) <= kFar)) continue;
        MixFloats(o + 0x64, 5); MixFloats(o + 0x138, 3); MixFloats(o + 0x15C, 3); MixFloats(o + 0x184, 1); MixFloats(o + 0x4B0, 1);
        if (const int16_t n = int16_t(Now16(o + 0xEA)); n >= 0) if (const uint32_t p = ModelOf(Now(o + 0xFC))) held.push_back({p, whole, uint32_t(n)});
        if (const int16_t n = int16_t(Now16(o + 0xEC)); n >= 0) if (const uint32_t p = ModelOf(Now(o + 0x100))) held.push_back({p, whole, uint32_t(n)});
        if (Now8(o + 0x9A) & 1) if (const uint32_t owner = Now(o + 0x18C); In(owner, 0x520)) if (const uint32_t w = ModelOf(Now(owner + 0xF8))) held.push_back({whole, w, Now(o + 0x190)});
    }
    std::vector<uint32_t>& moved = g_moved;
    moved.clear();
    const uint32_t head = Now(kCharaPcs + 0x4C);
    guard = 0;
    if (In(head)) for (uint32_t h = Now(head + 0x160); In(h, 0x190) && h != head && ++guard < 1000; h = Now(h + 0x160)) {
        const uint32_t model = Now(h + 0x168);
        if (model != 0 && Was(h + 0x168) == model && PoseModel(ctx, model)) moved.push_back(model);
    }
    for (uint32_t i = 0; i < 0x28; ++i) {                              // what the world map's menus show
        const uint32_t h = Now(0x802EA1C0u + 0x774 + i * 4), model = ModelOf(h);
        if (model != 0 && Was(0x802EA1C0u + 0x774 + i * 4) == h && Was(h + 0x168) == model && std::find(moved.begin(), moved.end(), model) == moved.end() && PoseModel(ctx, model)) moved.push_back(model);
    }
    const auto has = [&](uint32_t m) { return std::find(moved.begin(), moved.end(), m) != moved.end(); };
    for (const Held& h : held) if (has(h.part) && has(h.whole)) {
        KeepOn(h.part, h.whole, h.node);
        if (Now(h.part + 0xEC) == 0) { ctx->gpr[3] = g_posing = h.part; Pose(ctx); g_posing = 0; }
    }
    const uint32_t cursor[2] = {R32(kChara + 0x2064), R32(kChara + 0x206C)};
    for (const uint32_t model : moved) { Model m; if ((Now8(model + 0xA0) & 0x20) && Known(model, m)) Skin(ctx, m); }
    ::Memory::Write32(kChara + 0x2064, cursor[0]); ::Memory::Write32(kChara + 0x206C, cursor[1]);
}

// ---- the map
constexpr uint32_t kTreeSize = 0x4C, kMapObjSize = 0xF0, kMeshVertices = 0x2C, kBlockMark = 0x4B41;

void MixWrapped(uint32_t at) {                        // a texture going round and round: 0.98 to 0.02 is a small step
    const float a = WasF(at), b = NowF(at), d = b - a;
    if (d == 0 || !(std::fabs(d) <= 1.5f)) return;
    Put(at, b - (d - std::round(d)) * (1 - g_part));
}
void MixBytes(uint32_t at, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i, ++at) if (const int a = g_before[At(at)], b = g_now[At(at)]; a != b) ::Memory::Write8(at, uint8_t(std::lround(a + (b - a) * g_part)));
}
bool SameList(uint32_t at) { return Same(at + 4, 4) && Same(at + 0x10, 4) && In(Now(at + 0x10), 4) && Now(at + 4) <= 4096; }     // a CPtrArray

void MoveMap(CpuContext* ctx) {
    const uint32_t trees = Now16(kMap + 8), objects = Now16(kMap + 0xC), set = Now(kMap + 0x213D4);
    if (objects == 0 || objects > 512 || trees > 16 || Was16(kMap + 0xC) != objects || !Same(kMap + 0x213D4, 4)) return;
    for (uint32_t i = 0; i < objects; ++i) {
        const uint32_t o = kMap + 0x954 + i * kMapObjSize;
        if (!Same(o + 0x0C, 4)) continue;
        if (!Same(o + 0xB8, 48) && Length(Column(Load(g_now, o + 0xB8), 3) - Column(Load(g_before, o + 0xB8), 3)) <= kFar) MixMatrix(o + 0xB8);
        if (const int a = int16_t(Was16(o + 0x28)), b = int16_t(Now16(o + 0x28)); a != b) ::Memory::Write16(o + 0x28, uint16_t(int16_t(std::lround(a + (b - a) * g_part))));
        MixBytes(o + 0x23, 2); MixBytes(o + 0xE8, 4);
        // Water and flags: vertices between key shapes
        const uint32_t attribute = Now(o + 0xEC), mesh = Now(o + 0x0C);
        if (In(attribute, 0x30) && Now(attribute + 4) == 2 && In(mesh, 0x60)) {
            const uint32_t n = Now(attribute + 0x10), vertices = Now(mesh + kMeshVertices);
            if (n <= 20000 && In(vertices, n * 12) && Was(mesh + kMeshVertices) == vertices && !Same(vertices, n * 12)) {
                MixFloats(vertices, n * 3);
                GxGuestWrite::NotifyWrite(vertices, n * 12);
            }
        }
    }
    if (In(set, 0x24) && SameList(set + 8)) for (uint32_t i = 0, n = Now(set + 0xC); i < n; ++i) {
        const uint32_t slot = Now(set + 0x18) + i * 4;
        if (!In(slot)) break;
        const uint32_t m = Now(slot);
        if (!In(m, 0xA8) || Was(slot) != m) continue;
        for (uint32_t k = 0; k < 4; ++k) { const uint32_t t = m + 0x4C + k * 0x14; if (Now8(t)) MixWrapped(t + 4); if (Now8(t + 1)) MixWrapped(t + 8); }
        if (Same(m + 0x3C, 16)) MixBytes(m + 0xA4, 1);           // from one picture of an animated texture into the next
    }
    if (SameList(kMap + 0x21434)) for (uint32_t i = 0, n = std::min(Now(kMap + 0x21438), 64u); i < n; ++i) {
        const uint32_t slot = Now(kMap + 0x21444) + i * 4, shadow = In(slot) ? Now(slot) : 0;
        if (!In(shadow, 0xF4) || Was(slot) != shadow) continue;
        const uint32_t before[2] = {R32(shadow + 0x54), R32(shadow + 0x64)};
        MixWrapped(shadow + 0x54); MixWrapped(shadow + 0x64);
        if (before[0] != R32(shadow + 0x54) || before[1] != R32(shadow + 0x64)) Store(shadow + 0x78, Join(LoadLive(shadow + 0x48), LoadLive(shadow + 0x18)));
    }
    // What the camera sees, from where it is now
    if (g_cut || std::memcmp(&g_viewWas, &g_viewNow, sizeof(g_viewNow)) == 0) return;
    for (int i = 0; i < 3; ++i) ::Memory::Write32(kMap + 0x228EC + uint32_t(i) * 4, R32(kCamera + 0xE0 + uint32_t(i) * 4));
    ctx->gpr[3] = kMap; ctx->gpr[4] = kCamera + 4; ctx->gpr[5] = kCamera + 0x94;
    wide_mapview_8002fdb0(ctx);                       // not the game's own: it leaves out what only a wide screen shows
    for (uint32_t i = 0; i < trees; ++i) { ctx->gpr[3] = kMap + 0x14 + i * kTreeSize; func_8002E1C0(ctx); }
    for (uint32_t i = 0; i < objects; ++i) { ctx->gpr[3] = kMap + 0x954 + i * kMapObjSize; func_80028FD8(ctx); }
}

void MoveLights() {                                   // the list is made anew every game frame
    const uint32_t n = Now(kLights + 0xB8);
    if (n > 32 || Was(kLights + 0xB8) != n) return;
    for (uint32_t i = 0; i < n + 8; ++i) {
        const uint32_t l = i < 8 ? kLights + 0xBC + i * 0xB0 : kLights + 0x63C + (i - 8) * 0xB0;
        const V3 a{WasF(l + 4), WasF(l + 8), WasF(l + 0xC)}, b{NowF(l + 4), NowF(l + 8), NowF(l + 0xC)};
        if (Same(l, 0xB0) || !Same(l, 4) || !(Length(b - a) <= kFar)) continue;
        MixFloats(l + 4, 12); MixFloats(l + 0x38, 5); MixBytes(l + 0x50, 16);
    }
}

// The light that throws the shadows of a scene (CCharaPcs::SetTexShadowPos): a fire's moves with every game frame.
void MoveShadowLight() {
    constexpr uint32_t kFrom = kCharaPcs + 0x17C, kColour = kFrom + 0x10;
    const V3 a{WasF(kFrom), WasF(kFrom + 4), WasF(kFrom + 8)}, b{NowF(kFrom), NowF(kFrom + 4), NowF(kFrom + 8)};
    if (!(Length(b - a) <= kFar)) return;
    MixFloats(kFrom, 4); MixBytes(kColour, 4);
}

// ---- effects
struct Swarm { const char* file; uint32_t size, life, mixed, leaveFrom, leaveTo; };   // particles in one block: a used up one's place goes to a new one
constexpr Swarm kSwarms[] = {
    {"pppRyjMegaBirth.cpp", 0x60, 0x22, 0x58, 0x1C, 0x28}, {"pppRyjMegaBirthModel.cpp", 0xA0, 0x30, 0x9C, 0x30, 0x5C},
    {"pppYmMegaBirthShpTail2.cpp", 0x1B8, 0x22, 0x34, 0x1C, 0x28}, {"pppYmMegaBirthShpTail3.cpp", 0x1F8, 0x22, 0x34, 0x1C, 0x28},
    {"pppYmBreath.cpp", 0x60, 0x20, 0x54, 0x18, 0x28}, {"pppBreathModel.cpp", 0x98, 0x50, 0x90, 0x48, 0x58}, {"pppYmMiasma.cpp", 0x50, 0x28, 0x44, 0x20, 0x3C},
    {"pppRain.cpp", 0x20, 0x1C, 0x1C, 0, 0}, {"pppEmission.cpp", 0x10, 0x0A, 4, 0, 0},
};
constexpr const char* kPlainBlocks[] = {"pppLaser.cpp", "pppYmLaser.cpp", "pppColum.cpp", "pppYmMelt.cpp",
                                        "pppVtMime.cpp", "pppScreenBreak.cpp", "pppCharaBreak.cpp"};
std::unordered_map<const Swarm*, uint32_t> g_swarmLine;                // where in that file the particles are made: the first of its blocks

// Words of unknown kind: floats, and colours, which keep themselves twice: finely in four halfwords and then as they are drawn.
void MixWords(uint32_t at, uint32_t end) {
    const uint32_t first = at;
    const auto colour = [&](auto&& load16, auto&& load8) { for (uint32_t i = 0; i < 4; ++i) if (load16(at - 8 + i * 2) >> 7 != load8(at + i)) return false; return true; };
    for (; at + 4 <= end; at += 4) {
        const uint32_t a = Was(at), b = Now(at);
        if (a == b) continue;
        if (at >= first + 8 && colour(Now16, Now8) && colour(Was16, [](uint32_t p) { return uint32_t(g_before[At(p)]); })) { MixBytes(at, 4); continue; }
        if (!Plain(a) || !Plain(b)) continue;
        bool small = true;                            // then byte by byte is as good, and right for a colour too
        for (int s = 0; s < 32; s += 8) if (std::abs(int(a >> s & 0xFF) - int(b >> s & 0xFF)) > 24) small = false;
        if (small) MixBytes(at, 4); else Put(at, Mix(AsFloat(a), AsFloat(b)));
    }
}

// The places something was at in its last n steps, in a ring: the newest at `head`. The game takes one step in most of
// its frames, and now and then two. Each place moves along the way to where it is now.
bool MoveTail(uint32_t places, uint32_t n, uint32_t head, uint32_t headWas) {
    if (head >= n || headWas >= n) return false;
    const uint32_t steps = (headWas + n - head) % n;
    if (steps == 0 || steps > 8) return false;
    const auto at = [&](uint32_t age) { return places + (head + age) % n * 12; };
    for (uint32_t age = steps; age < n; ++age) if (!Same(at(age), 12)) return false;
    const float back = float(steps) * (1 - g_part);
    const auto was = [&](uint32_t age, uint32_t k) { return age < n ? Now(at(age) + k) : Was(at(age - n) + k); };
    for (uint32_t age = 0; age < n; ++age) for (uint32_t k = 0; k < 12; k += 4) {
        const uint32_t whole = uint32_t(back), b = was(age + whole, k), a = back > float(whole) ? was(age + whole + 1, k) : b;
        if (Plain(a) && Plain(b)) Put(at(age) + k, AsFloat(b) + (AsFloat(a) - AsFloat(b)) * (back - float(whole)));
    }
    return true;
}
// A ribbon behind a moving thing (pppYmTracer, pppYmTracer2): the newest place first, the others pushed on by as many as
// were added. Each has two ends, at +0 and +0x10.
void MoveRibbon(uint32_t data, uint32_t n, uint32_t size, uint32_t lit, bool curved) {
    // A point with a zero in it is one the game leaves out: there was no place for it yet. Going towards one would make it a place.
    const auto live = [&](uint32_t i, bool now) {
        const uint32_t p = data + i * size;
        const int16_t left = int16_t(now ? Now16(p + lit) : Was16(p + lit));       // frames to live, or yes or no in the first byte
        if (curved ? left <= 0 : left >> 8 == 0) return false;
        for (const uint32_t k : {0, 4, 8, 0x10, 0x14, 0x18}) if ((now ? NowF(p + k) : WasF(p + k)) == 0) return false;
        return true;
    };
    const auto same = [&](uint32_t was, uint32_t now) { return std::memcmp(&g_before[At(data + was * size)], &g_now[At(data + now * size)], 12) == 0 && std::memcmp(&g_before[At(data + was * size + 0x10)], &g_now[At(data + now * size + 0x10)], 12) == 0; };
    uint32_t alive = 0, before = 0, added = 0;
    while (alive < n && live(alive, true)) ++alive;
    while (before < n && live(before, false)) ++before;
    const uint32_t from = curved ? 1 : 0;                              // a curve is put in behind the newest two
    if (alive < 2 || before <= from) return;
    for (uint32_t s = 1; s <= 16 && s + from < alive && added == 0; ++s) {
        uint32_t hits = 0;
        bool all = true;
        for (uint32_t i = from; i < before && i + s < alive && all; ++i) { all = same(i, i + s); ++hits; }
        if (all && hits != 0) added = s;
    }
    if (added == 0) return;
    for (uint32_t i = 0; i < alive; ++i) {
        const float back = float(curved && i == 0 ? 1 : added) * (1 - g_part);
        const uint32_t whole = uint32_t(back), b = std::min(i + whole, alive - 1), a = std::min(b + 1, alive - 1);
        for (uint32_t k = 0; k < 0x1C; k += 4) {
            if (k == 12) continue;
            const uint32_t to = Now(data + b * size + k), older = Now(data + a * size + k);
            if (Plain(to) && Plain(older)) Put(data + i * size + k, AsFloat(to) + (AsFloat(older) - AsFloat(to)) * (back - float(whole)));
        }
    }
}
// A ring among a particle's own data (pppKeShpTail, 2X, 3X); gives its size, or 0 if there is none here.
uint32_t MoveOwnTail(uint32_t w, uint32_t end) {
    if (w + 0x17C <= end && Now8(w) == 31 && g_before[At(w)] == 31 && MoveTail(w + 8, 31, Now8(w + 1), g_before[At(w + 1)])) return 0x17C;
    if (w + 0x1C4 <= end && Now8(w + 0x1C3) == 1 && g_before[At(w + 0x1C3)] == 1 && MoveTail(w + 0x30, 28, Now8(w + 0x1C2), g_before[At(w + 0x1C2)])) return 0x1C4;
    return 0;
}
// A level's name is written by a pen: its ink ends where the pen is.
void MoveInk(uint32_t w, uint32_t graph, uint32_t graphWas) {
    const uint32_t ink = Now(w);
    if (!In(ink, 0x40) || ink < kRam + 0x4000 || Was(w) != ink || Now16(ink - 0x40) != kBlockMark || !Same(ink - 0x40 + 0x18, 0x26)) return;
    const char* const file = reinterpret_cast<const char*>(&g_now[At(ink - 0x40 + 0x1A)]);
    const uint32_t size = Now(ink - 0x40 + 0x10), n = Now16(w + 4), was = Was16(w + 4);
    if (std::strncmp(file, "pppLocationTitle.cpp", 0x24) == 0) {       // points are added at the end
        if (was > n || n * 0x1C > size || !In(ink, n * 0x1C)) return;
        for (uint32_t i = 0; i < was; ++i) { MixBytes(ink + i * 0x1C + 0xC, 4); MixFloats(ink + i * 0x1C + 0x10, 1); }
        ::Memory::Write16(w + 4, uint16_t(was + uint32_t(std::lround(float(n - was) * g_part))));
    } else if (std::strncmp(file, "LocationTitle2.cpp", 0x24) == 0) {  // points before this frame's are gone
        if (n * 0x24 > size || !In(ink, n * 0x24) || graph <= graphWas) return;
        std::vector<uint32_t> going;
        for (uint32_t i = 0; i < n; ++i) if (const uint32_t f = Now16(ink + i * 0x24 + 0x1C); f >= graphWas && f < graph) going.push_back(ink + i * 0x24 + 0x1C);
        for (size_t i = size_t(std::lround(float(going.size()) * g_part)); i < going.size(); ++i) ::Memory::Write16(going[i], uint16_t(graph));
    }
}

// What bends the picture behind it (pppYmDeformationMdl, Shp, Screen) turns to and fro by whole degrees: the angle and
// which way, how strongly, and at +0x10 how many degrees a step.
void MoveBend(uint32_t w) {
    if (Same(w, 4) || Now8(w + 2) > 1 || Now8(w + 3) != g_before[At(w + 3)] || Plain(Now(w))) return;
    const int a = int16_t(Was16(w)), b = int16_t(Now16(w));
    const float turn = std::fabs(NowF(w + 0x10));
    if (a != b && turn >= 1 && turn < 180 && std::abs(b - a) <= 2 * int(turn) + 1) ::Memory::Write16(w, uint16_t(int16_t(std::lround(a + (b - a) * g_part))));
}

// Where an effect is on the screen is worked out when it is drawn. One that was not drawn a game frame ago, as in its first
// steps, has something there that was never meant to be seen: another effect's place, or any size at all.
bool SeenBefore(uint32_t o) {
    const Mtx34 a = Load(g_before, o + 0x40), b = Load(g_now, o + 0x40);
    const bool young = Was(o + 0xC) <= 0x2000;
    const float was = Length(Column(a, 0)) + Length(Column(a, 1)) + Length(Column(a, 2)), now = Length(Column(b, 0)) + Length(Column(b, 1)) + Length(Column(b, 2));
    const float most = young ? 1.3f : 3.0f;
    return was <= now * most && now <= was * most && Length(Column(b, 3) - Column(a, 3)) < (young ? 15.0f : 100.0f);
}

void MoveParticle(uint32_t o, uint32_t size) {        // one _pppPObject
    const uint32_t owner = Now(o + 8);
    if (!In(owner, 0x10) || Now8(o + 0x7C) != 0) return;
    const uint32_t kind = Now(owner);
    const int32_t age = int32_t(Now(o + 0xC) - Was(o + 0xC));
    const bool known = Was(o + 8) == owner && Was(owner) == kind && age >= 0 && age <= 0x8000 && g_before[At(o + 0x7C)] == 0;
    if (known && In(kind, 0x28)) {
        MixMatrix(o + 0x10);
        const uint32_t end = o + std::min(Now(kind + 0x20), size);
        uint32_t from = o + 0x80;
        std::vector<std::pair<uint32_t, uint32_t>> tails;
        for (uint32_t w = from; w + 4 <= end;) {
            const uint32_t tail = MoveOwnTail(w, end);
            if (!tail) { w += 4; continue; }
            MixWords(from, w);
            tails.push_back({w, w + tail});
            from = w += tail;
        }
        MixWords(from, end);
        for (uint32_t w = o + 0x80; w + 0x14 <= end; w += 4) { 
            // The numbers of a tail look like an angle: turning those chose another place as its newest, and its light jumped.
            if (std::any_of(tails.begin(), tails.end(), [&](const auto& t) { return w + 0x14 > t.first && w < t.second; })) continue;
            MoveInk(w, Now(o + 0xC) >> 12, Was(o + 0xC) >> 12);
            MoveBend(w);
        }
        if (!Same(o + 0x40, 48) && !g_cut) {                          // as the camera sees it
            if (SeenBefore(o)) MixMatrix(o + 0x40); else Store(o + 0x40, Join(g_view, Join(g_placeNow, Load(g_now, o + 0x40))));
        }
    } else if (!g_cut) Store(o + 0x40, Join(g_view, Join(g_placeNow, Load(g_now, o + 0x40))));
}

void MoveBlock(uint32_t block) {
    const uint32_t data = block + 0x40, size = Now(block + 0x10);
    const char* file = reinterpret_cast<const char*>(&g_now[At(block + 0x1A)]);
    if (size < 4 || size > 0x40000 || !In(data, size)) return;
    if (std::strncmp(file, "pppPart.cpp", 0x24) == 0) { MoveParticle(data, size); return; }
    if (Same(data, size) || !Same(block + 0x18, 0x26) || !Same(block + 0x10, 4)) return;
    for (const Swarm& s : kSwarms) if (std::strncmp(file, s.file, 0x24) == 0) {
        uint32_t& line = g_swarmLine.try_emplace(&s, 0xFFFF).first->second;
        line = std::min(line, Now16(block + 0x18));
        if (Now16(block + 0x18) != line) {                             // the groups of a breath: flying on their own
            if (Now(data) == 1 && Was(data) == 1 && In(Now(data + 4)) && In(Now(data + 8)))
                for (uint32_t g = data; g + 0x5C <= data + size; g += 0x5C) if (Now(g) == 1 && Was(g) == 1) { MixFloats(g + 0xC, 8); MixMatrix(g + 0x2C); }
            return;
        }
        for (uint32_t p = data; p + s.size <= data + size; p += s.size) {
            const uint32_t a = Was16(p + s.life), b = Now16(p + s.life);
            if (a == 0 || b == 0 || b > a || Same(p, s.size)) continue;
            const uint32_t stop = s.leaveTo ? s.leaveFrom : s.mixed;
            MixFloats(p, stop / 4);
            if (s.leaveTo) MixFloats(p + s.leaveTo, (s.mixed - s.leaveTo) / 4);
            if (s.size == 0x1B8 || s.size == 0x1F8) MoveTail(p + (s.size == 0x1B8 ? 0x40 : 0x80), 31, Now8(p + 0x38), g_before[At(p + 0x38)]);
            if (s.size == 0xA0) for (uint32_t i = 0; i < 3; ++i) {      // turned by whole numbers
                const int32_t from = int32_t(Was(p + 0x38 + i * 4)), to = int32_t(Now(p + 0x38 + i * 4));
                if (std::abs(to - from) < 0x8000) ::Memory::Write32(p + 0x38 + i * 4, uint32_t(int32_t(std::lround(from + (to - from) * double(g_part)))));
            }
        }
        return;
    }
    if (std::strncmp(file, "pppYmTracer.cpp", 0x24) == 0) { MoveRibbon(data, size / 0x28, 0x28, 0x20, true); return; }
    if (std::strncmp(file, "pppYmTracer2.cpp", 0x24) == 0) { MoveRibbon(data, size / 0x28, 0x28, 0x20, false); return; }
    for (const char* plain : kPlainBlocks) if (std::strncmp(file, plain, 0x24) == 0) { MixFloats(data, size / 4); return; }
    if (std::strncmp(file, "pppMana2.cpp", 0x24) == 0 || std::strncmp(file, "pppYmMana.cpp", 0x24) == 0)          // water in the chalice
        if (size == 0xDC0 || size == 0x940 || size == 0x4C0) MixFloats(data, size / 4);
}

uint32_t FirstBlock(uint32_t stage) { const uint32_t head = Now(stage + 0x110); return In(head, 0x40) ? Now(head + 8) : 0; }

void ListEffects(const std::vector<uint32_t>& stages) {
    std::unordered_map<std::string, int> files;
    for (const uint32_t stage : stages) for (uint32_t b = FirstBlock(stage), n = 0; In(b, 0x40) && b < Now(stage + 0xC) && ++n < 20000; b = Now(b + 8)) {
        if (Now16(b) != kBlockMark) { files["stopped at mark " + std::to_string(Now16(b))]++; break; }
        if (Now8(b + 2) & 4) files[std::string(reinterpret_cast<const char*>(&g_now[At(b + 0x1A)])) + ":" + std::to_string(Now16(b + 0x18)) + (Same(b + 0x40, Now(b + 0x10)) ? " still" : "")]++;
    }
    std::string all;
    for (const auto& [name, n] : files) all += "\n    " + name + " x" + std::to_string(n);
    RT_LOGF(RT_TAG_GX, "smooth check: tick %u, %zu effect heaps:%s\n", g_tick, stages.size(), all.c_str());
}

void MoveEffects() {
    std::vector<uint32_t> stages;
    for (uint32_t i = 0; i < 0x180; ++i) {
        const uint32_t m = kParts + i * 0x158;
        const uint32_t set = Now(m);
        if (int32_t(Now(m + 0x14)) == -0x1000 || !In(set, 8)) continue;
        if (const uint32_t stage = Now(set + 4); In(stage, 0x120) && std::find(stages.begin(), stages.end(), stage) == stages.end()) stages.push_back(stage);
        if (Was(m) != set || !Same(m + 4, 4) || !Same(m + 0x74, 4) || int32_t(Was(m + 0x14)) == -0x1000) continue;
        if (int32_t(Now(m + 0x34)) <= 0x2000 && int32_t(Was(m + 0x34)) > int32_t(Now(m + 0x34))) continue;       // its count began anew: another of the kind took the place of one that ended
        if (int32_t(Was(m + 0x34)) <= 0x1000) continue;       // in its first step an effect has no place yet: that is the middle of the level or anything at all
        const V3 a = Column(Load(g_before, m + 0x78), 3), b = Column(Load(g_now, m + 0x78), 3);
        if (!(Length(b - a) <= 3 * kFar)) continue;
        MixMatrix(m + 0x78);
        MixFloats(m + 8, 3); MixFloats(m + 0x28, 3); MixFloats(m + 0x38, 15);
    }
    if (static const bool list = std::getenv("WIICOMPILED_SMOOTH_CHECK") != nullptr; list && g_tick % 50 == 0) ListEffects(stages);
    for (const uint32_t stage : stages) {
        const uint32_t end = Now(stage + 0xC);
        int guard = 0;
        for (uint32_t b = FirstBlock(stage); In(b, 0x40) && b < end && ++guard < 20000; b = Now(b + 8)) {
            if (Now16(b) != kBlockMark) break;
            if (Now8(b + 2) & 4) MoveBlock(b);
        }
    }
}

void MoveFades() {
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t f = 0x80268E90u + 4 + i * 0x2C;
        const int now = int(Now(f)), was = int(Was(f)), all = int(Now(f + 4));
        if (i == 1) {                                 // the script says every game frame how dark it is, in two colours
            const bool on = now != 0 || Now(f + 0x10) != 0, wasOn = was != 0 || Was(f + 0x10) != 0;
            if (on && wasOn && Same(f + 0x10, 8)) MixBytes(f + 8, 8);
            else if (on && !wasOn) for (const uint32_t alpha : {f + 0xB, f + 0xF}) ::Memory::Write8(alpha, uint8_t(std::lround(Now8(alpha) * g_part)));
            continue;
        }
        if (was != now + 1 || !Same(f + 4, 0x18) || all <= 0 || all > 100000 || (i == 0 && was >= all - 1)) continue;
        ::Memory::Write32(f, uint32_t(std::lround((float(now) + 1 - g_part) * 256))); ::Memory::Write32(f + 4, uint32_t(all * 256));
        MixFloats(f + 0x1C, 4);
    }
}

// ---- menus: pictures that slide or fade in, the windows people talk in, the commands
void MixShort(uint32_t at) {
    const int a = int16_t(Was16(at)), b = int16_t(Now16(at));
    if (a != b) ::Memory::Write16(at, uint16_t(int16_t(std::lround(a + (b - a) * g_part))));
}
void MoveMenus() {
    constexpr uint32_t kMenuPcs = 0x802EA1C0u;
    std::vector<uint32_t> lists{Now(kMenuPcs + 0x84C), Now(kMenuPcs + 0x850)};
    FfccMenus::PictureLists(lists);
    for (const uint32_t list : lists) {
        if (!In(list, 8 + 64 * 0x40)) continue;
        const uint32_t n = Now16(list);
        if (n > 64 || Was16(list) != n) continue;
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t s = list + 8 + i * 0x40;           // CMenuPcs::Sprt2
            if (!Same(s + 4, 4) || !Same(s + 0x18, 8)) continue;
            MixShort(s); MixShort(s + 2);
            MixFloats(s + 0x10, 1); MixFloats(s + 0x30, 2);
        }
    }
    for (uint32_t i = 0; i < 12; ++i) {
        const uint32_t w = Now(kMenuPcs + 0x10C + i * 4);     // CMesMenu
        if (!In(w, 0x3D88 - kWindowShift) || Was(kMenuPcs + 0x10C + i * 4) != w || Now(w + 8) == 0 || !Same(w + 8, 4)) continue;
        MixFloats(w + 0x3D6C - kFrameShift, 7 - (kWindowShift - kFrameShift) / 4);
        const int now = int(Now(w + 0x10)), all = int(Now(w + 0x14));
        if (int(Was(w + 0x10)) + 1 != now || !Same(w + 0xC, 4) || !Same(w + 0x14, 4) || all <= 0 || all > 1000) continue;
        ::Memory::Write32(w + 0x10, uint32_t(std::lround((float(now) - 1 + g_part) * 256))); ::Memory::Write32(w + 0x14, uint32_t(all * 256));
    }
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t r = Now(kMenuPcs + 0x13C + i * 4);     // CRingMenu
        if (In(r, 0x520) && Was(kMenuPcs + 0x13C + i * 4) == r && Same(r + 0x508, 4)) MixFloats(r + 0x50C, 1);
    }
}

void MoveEverything(CpuContext* ctx, float part) {
    g_part = part;
    MoveCamera();
    g_moved.clear();
    if (!g_cut) {                                     // a new shot opens with everybody in place
        MoveMap(ctx);
        MoveLights();
        MoveShadowLight();
        MoveEffects();
        MoveCharacters(ctx);
    }
    MoveFades();
    MoveMenus();
    MixFloats(0x802FF414u, 15);                       // the wheel of the world map's menu: where its things and their names are
}

// WIICOMPILED_SMOOTH_CHECK=1: taken all the way to this game frame, everything has to be where the game put it.
void CheckArrival() {
    static int ticks = 0, models = 0, wrong = 0; static float worst = 0;
    for (const uint32_t at : g_moved) {
        Model m; if (!Known(at, m)) continue;
        float off = 0; uint32_t bone = 0;
        for (uint32_t i = 0; i < m.count; ++i) for (uint32_t k = 0; k < 12; ++k) {
            const uint32_t a = m.nodes + i * 0xC0 + 0x6C + k * 4;
            if (const float d = std::fabs(::Memory::ReadFloat32(a) - NowF(a)); d > off) { off = d; bone = i; }
        }
        ++models;
        if (off > 0.02f) if (++wrong <= 40) RT_LOGF(RT_TAG_GX, "smooth check: tick %u model %08x bone %u/%u off by %.3f, blend %u>%u, time %.2f>%.2f\n", g_tick, at, bone, m.count, off,
            Was16(at + 0xD8), Now16(at + 0xD8), g_poses[at].was.time, g_poses[at].now.time);
        worst = std::max(worst, off);
    }
    if (++ticks % 200 == 0) { RT_LOGF(RT_TAG_GX, "smooth check: %d models posed, %d not where they should be, worst %.4f\n", models, wrong, worst); }
}
} // namespace SmoothImpl
