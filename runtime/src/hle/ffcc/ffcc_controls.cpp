#include "ffcc_controls.h"

#include "online/online_draw.h"

#include "hle_stubs.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <dolphin/pad.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)

extern "C" bool FfccPadConnected(uint32_t port);

namespace {
using namespace FfccOnline;

constexpr uint32_t kPorts = 4;
std::array<bool, kPorts> g_keys{};                         // the player's last press was on the keyboard
uint32_t g_last = 0;
bool g_open = false, g_f1 = false;

SDL_Gamepad* Gamepad(uint32_t port) {
    const s32 index = PADGetIndexForPort(port);
    return index < 0 ? nullptr : PADGetSDLGamepadForIndex(static_cast<u32>(index));
}
bool HasKeys(uint32_t port) { u32 n = 0; return PADGetKeyButtonBindings(port, &n) != nullptr; }
bool OnKeys(uint32_t port) { return HasKeys(port) && (g_keys[port] || !Gamepad(port)); }

std::string KeyName(s32 code) {
    if (code <= 0 || code >= SDL_SCANCODE_COUNT) return code < 0 && code != PAD_KEY_INVALID ? "Mouse" : "";
    // As printed on this keyboard: the same place is another letter in other countries.
    const char* const name = SDL_GetKeyName(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(code), SDL_KMOD_NONE, false));
    std::string out = name ? name : "";
    if (out.empty() || std::any_of(out.begin(), out.end(), [](char c) { return uint8_t(c) < 0x20 || uint8_t(c) > 0x7E; }))
        out = SDL_GetScancodeName(static_cast<SDL_Scancode>(code));
    if (out == "Return") return "Enter";
    if (out.rfind("Keypad ", 0) == 0) return "Num " + out.substr(7);
    return out;
}

enum class Brand { Xbox, PlayStation, Switch, GameCube, Other };
Brand BrandOf(SDL_Gamepad* pad) {
    switch (SDL_GetGamepadType(pad)) {
        case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: return Brand::Xbox;
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return Brand::PlayStation;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Brand::Switch;
        case SDL_GAMEPAD_TYPE_GAMECUBE: return Brand::GameCube;
        default: return Brand::Other;
    }
}
const char* TriggerName(Brand b, bool right) {
    switch (b) {
        case Brand::PlayStation: return right ? "R2" : "L2";
        case Brand::Switch: return right ? "ZR" : "ZL";
        case Brand::GameCube: return right ? "R" : "L";
        default: return right ? "RT" : "LT";
    }
}
std::string ButtonName(SDL_Gamepad* pad, u32 native) {
    const Brand b = BrandOf(pad);
    if (PADIsAxisButton(native)) {
        const u32 axis = PADAxisButtonAxis(native);
        if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return TriggerName(b, axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        return axis == SDL_GAMEPAD_AXIS_LEFTX || axis == SDL_GAMEPAD_AXIS_LEFTY ? "Left stick" : "Right stick";
    }
    if (native >= SDL_GAMEPAD_BUTTON_COUNT) return "";
    const auto button = static_cast<SDL_GamepadButton>(native);
    switch (SDL_GetGamepadButtonLabel(pad, button)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default: break;
    }
    const auto by = [&](const char* xbox, const char* station, const char* nintendo, const char* cube) {
        return std::string(b == Brand::PlayStation ? station : b == Brand::Switch ? nintendo : b == Brand::GameCube ? cube : xbox);
    };
    switch (button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return "A";
        case SDL_GAMEPAD_BUTTON_EAST: return "B";
        case SDL_GAMEPAD_BUTTON_WEST: return "X";
        case SDL_GAMEPAD_BUTTON_NORTH: return "Y";
        case SDL_GAMEPAD_BUTTON_START:
            switch (SDL_GetGamepadType(pad)) {
                case SDL_GAMEPAD_TYPE_XBOXONE: return "Menu";
                case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return "Options";
                default: return b == Brand::Switch ? "+" : "START";
            }
        case SDL_GAMEPAD_BUTTON_BACK: return by("Back", "Share", "-", "Back");
        case SDL_GAMEPAD_BUTTON_GUIDE: return "Guide";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return by("LB", "L1", "L", "L");
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return by("RB", "R1", "R", "Z");
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return by("LS", "L3", "Left stick", "Left stick");
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return by("RS", "R3", "Right stick", "Right stick");
        case SDL_GAMEPAD_BUTTON_MISC3: return b == Brand::GameCube ? "L" : "Extra 3";
        case SDL_GAMEPAD_BUTTON_MISC4: return b == Brand::GameCube ? "R" : "Extra 4";
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return "Cross up";
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "Cross down";
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "Cross left";
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "Cross right";
        default: { const char* const n = PADGetNativeButtonName(native); return n ? n : ""; }
    }
}

std::string Moving(uint32_t port) {
    if (!OnKeys(port)) return "Left stick";
    std::vector<std::string> names;
    u32 n = 0;
    if (const PADKeyAxisBinding* const keys = PADGetKeyAxisBindings(port, &n))
        for (const PADAxis axis : {PAD_AXIS_LEFT_Y_POS, PAD_AXIS_LEFT_X_NEG, PAD_AXIS_LEFT_Y_NEG, PAD_AXIS_LEFT_X_POS})
            for (u32 i = 0; i < n; ++i) if (keys[i].padAxis == axis) names.push_back(KeyName(keys[i].scancode));
    if (names.size() != 4 || std::any_of(names.begin(), names.end(), [](const std::string& s) { return s.empty(); })) {
        names.clear();
        for (const uint16_t b : {PAD_BUTTON_UP, PAD_BUTTON_LEFT, PAD_BUTTON_DOWN, PAD_BUTTON_RIGHT}) names.push_back(FfccControls::Name(port, b));
    }
    if (names == std::vector<std::string>{"Up", "Left", "Down", "Right"}) return "Arrow keys";
    if (std::all_of(names.begin(), names.end(), [](const std::string& s) { return s.rfind("Num ", 0) == 0; })) {
        std::string out = "Num ";
        for (const std::string& s : names) out += s.substr(4) + " ";
        return out;
    }
    return names[0] + " " + names[1] + " " + names[2] + " " + names[3];
}
std::string Holding(uint32_t port) {
    if (OnKeys(port)) return "Keyboard";
    SDL_Gamepad* const pad = Gamepad(port);
    if (!pad) return "Controller";
    switch (BrandOf(pad)) {
        case Brand::Xbox: return "Xbox";
        case Brand::PlayStation: return "PlayStation";
        case Brand::Switch: return "Switch";
        case Brand::GameCube: return "GameCube";
        default: return "Controller";
    }
}
} // namespace

namespace FfccControls {

// For tests without a controller at hand: WIICOMPILED_TEST_GAMEPAD=<maker> <model>, both hexadecimal.
void PretendGamepad() {
    static bool done = false;
    if (std::exchange(done, true)) return;
    const char* const ids = std::getenv("WIICOMPILED_TEST_GAMEPAD");
    unsigned vendor = 0, product = 0;
    if (!ids || std::sscanf(ids, "%x %x", &vendor, &product) != 2) return;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = Uint16(vendor);
    desc.product_id = Uint16(product);
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Test gamepad";
    if (!SDL_AttachVirtualJoystick(&desc)) std::fprintf(stderr, "test gamepad: %s\n", SDL_GetError());
}

void Watch() {
    PretendGamepad();
    int count = 0;
    const bool* const keys = SDL_GetKeyboardState(&count);
    const bool focus = SDL_GetKeyboardFocus() != nullptr;
    const auto down = [&](s32 code) { return focus && code > 0 && code < count && keys[code]; };
    for (uint32_t port = 0; port < kPorts; ++port) {
        u32 n = 0;
        bool typed = false, pressed = false;
        if (const PADKeyButtonBinding* const b = PADGetKeyButtonBindings(port, &n)) for (u32 i = 0; i < n; ++i) typed |= down(b[i].scancode);
        if (const PADKeyAxisBinding* const a = PADGetKeyAxisBindings(port, &n)) for (u32 i = 0; i < n; ++i) typed |= down(a[i].scancode);
        if (SDL_Gamepad* const pad = Gamepad(port)) {
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) pressed |= SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(b));
            for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a) pressed |= std::abs(int(SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(a)))) > 16000;
        }
        if (pressed) g_keys[port] = false; else if (typed) g_keys[port] = true;
        if (pressed || typed) g_last = port;
    }
    static const bool always = std::getenv("WIICOMPILED_SHOW_CONTROLS") != nullptr;      // for tests
    const bool f1 = down(SDL_SCANCODE_F1);
    if (f1 && !g_f1) g_open = !g_open;
    g_f1 = f1;
    g_open |= always;
}

std::string Name(uint32_t port, uint16_t button) {
    u32 n = 0;
    if (OnKeys(port)) {
        if (const PADKeyButtonBinding* const b = PADGetKeyButtonBindings(port, &n)) for (u32 i = 0; i < n; ++i) if (b[i].padButton == button) return KeyName(b[i].scancode);
        return "";
    }
    SDL_Gamepad* const pad = Gamepad(port);
    if (!pad) return button == PAD_BUTTON_A ? "A" : button == PAD_BUTTON_B ? "B" : button == PAD_BUTTON_X ? "X" : button == PAD_BUTTON_Y ? "Y" :
                     button == PAD_BUTTON_START ? "START" : button == PAD_TRIGGER_L ? "L" : button == PAD_TRIGGER_R ? "R" : button == PAD_TRIGGER_Z ? "Z" : "";
    for (PADButtonMapping* const map : {PADGetButtonMappings(port, &n), PADGetAltButtonMappings(port, &n)})
        for (u32 i = 0; map && i < PAD_BUTTON_COUNT; ++i) if (map[i].padButton == button) if (const std::string s = ButtonName(pad, map[i].nativeButton); !s.empty()) return s;
    if (button == PAD_TRIGGER_L || button == PAD_TRIGGER_R) return TriggerName(BrandOf(pad), button == PAD_TRIGGER_R);     // the analog ones
    return "";
}

std::string Hint(const std::string& text, int port) {
    const uint32_t who = port < 0 ? g_last : uint32_t(port) % kPorts;
    static constexpr std::pair<const char*, uint16_t> words[] = {{"A", PAD_BUTTON_A}, {"B", PAD_BUTTON_B}, {"X", PAD_BUTTON_X}, {"Y", PAD_BUTTON_Y}, {"Z", PAD_TRIGGER_Z}, {"START", PAD_BUTTON_START}};
    std::string out;
    for (size_t at = 0; at < text.size();) {
        bool found = false;
        if (at == 0 || text[at - 1] == ' ') for (const auto& [word, button] : words) {
            const std::string w = std::string(word) + ":";
            if (text.compare(at, w.size(), w) != 0) continue;
            const std::string name = Name(who, button);
            out += (name.empty() ? word : name) + ":";
            at += w.size();
            found = true;
            break;
        }
        if (!found) out += text[at++];
    }
    return out;
}

void Draw(CpuContext* ctx, bool invite) {
    if (!g_open && !invite) return;
    Painter p(ctx);
    p.Text(-200, -200, " ", kCream, 0.7f);                 // the game leaves its font in another mode; measure in ours
    if (!g_open) { p.Shade(500, 8, 132, 22, 0.5f); p.Line(566, 19, "F1: Controls", kCream, 0.6f, 0.5f); return; }
    struct Row { const char* what; uint16_t button; const char* cube; };
    static constexpr Row rows[] = {
        {"Move", 0, ""}, {"Use the command, confirm", PAD_BUTTON_A, "A"}, {"Pick up, put down, cancel", PAD_BUTTON_B, "B"},
        {"Next command", PAD_TRIGGER_R, "R"}, {"Previous command", PAD_TRIGGER_L, "L"}, {"Menu", PAD_BUTTON_Y, "Y"},
        {"Moogle carries the chalice (alone)", PAD_BUTTON_X, "X"}, {"Menu, skip a scene", PAD_BUTTON_START, "START"},
        {"Caravan options (menu, map)", PAD_TRIGGER_Z, "Z"},
    };
    std::vector<uint32_t> ports;
    for (uint32_t i = 0; i < kPorts; ++i) if (FfccPadConnected(i)) ports.push_back(i);
    p.Shade(0, 0, 640, 448, 0.93f);
    p.Centered(320, 34, "Controls", kGold, 1.1f);
    const float left = 278, width = (616 - left) / float(ports.size()), size = ports.size() > 2 ? 0.5f : 0.65f;
    const auto fit = [&](float x, float y, const std::string& s, int tint) { p.Line(x, y, s, tint, std::min(size, size * (width - 8) / std::max(1.0f, p.Width(s, size))), 0.5f); };
    for (size_t i = 0; i < ports.size(); ++i) {
        const float x = left + width * (float(i) + 0.5f);
        fit(x, 88, "Player " + std::to_string(ports[i] + 1), kGold);
        fit(x, 107, Holding(ports[i]), kGrey);
    }
    float y = 126;
    for (const Row& r : rows) {
        p.Shade(20, y - 3, 600, 25, 0.35f);
        p.Line(30, y + 9.5f, r.what, kCream, 0.6f);
        for (size_t i = 0; i < ports.size(); ++i) fit(left + width * (float(i) + 0.5f), y + 9.5f, r.button ? Name(ports[i], r.button) : Moving(ports[i]), kCream);
        y += 28;
    }
    p.Centered(320, 384, "The game's own texts show the buttons of a GameCube controller:", kGrey, 0.55f);
    p.Centered(320, 400, Hint("A: " + std::string("green A   B: red B   Y: Y   X: X   START: Start")), kGrey, 0.55f);
    p.Centered(320, 422, "F1: Close      F10: Change the buttons", kGold, 0.6f);
}

} // namespace FfccControls

#endif // RECOMP_PROJECT_FFCC
