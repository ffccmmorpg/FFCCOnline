#include "online_link.h"
#include "runtime_config.h"

#include <SDL3/SDL_video.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

#if defined(RECOMP_PROJECT_FFCC)

namespace fs = std::filesystem;

namespace FfccOnline {
namespace {

constexpr const char* kScheme = "ffcconline:";
std::optional<JoinLink> g_first;

fs::path LinkFile() { return RuntimeConfigFile::ApplicationDataDirectory() / "online" / "link.txt"; }

int Digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
bool Decode(const std::string& in, std::string& out) {
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '%') {
            const int high = i + 2 < in.size() ? Digit(in[i + 1]) : -1, low = high < 0 ? -1 : Digit(in[i + 2]);
            if (low < 0) return false;
            c = char(high * 16 + low);
            i += 2;
        }
        if (c < 32 || c > 126) return false;
        out += c;
    }
    return true;
}
bool StartsWith(const std::string& text, const std::string& with) {
    if (text.size() < with.size()) return false;
    for (size_t i = 0; i < with.size(); ++i) if ((text[i] >= 'A' && text[i] <= 'Z' ? char(text[i] + 32) : text[i]) != with[i]) return false;
    return true;
}

} // namespace

bool ReadLink(const std::string& text, JoinLink& out) {
    const std::string start = std::string(kScheme) + "//join/";
    if (text.size() > 400 || !StartsWith(text, start)) return false;
    const size_t ask = text.find('?');
    JoinLink l;
    l.door = text.substr(start.size(), ask == std::string::npos ? ask : ask - start.size());
    if (!l.door.empty() && l.door.back() == '/') l.door.pop_back();
    if (l.door.size() != 16 || l.door.find_first_not_of("0123456789abcdef") != std::string::npos || ask == std::string::npos) return false;
    for (size_t at = ask + 1; at <= text.size();) {
        const size_t end = std::min(text.find('&', at), text.size());
        const std::string part = text.substr(at, end - at);
        if (StartsWith(part, "s=") && !Decode(part.substr(2), l.server)) return false;
        if (StartsWith(part, "p=") && !Decode(part.substr(2), l.password)) return false;
        at = end + 1;
    }
    if (l.server.empty() || l.server.size() > 60 || l.server.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:[]") != std::string::npos || l.password.size() > 24) return false;
    out = std::move(l);
    return true;
}

bool TakeLink(JoinLink& out) {
    if (g_first) { out = *g_first; g_first.reset(); return true; }
    std::error_code ec;
    const fs::path file = LinkFile();
    if (!fs::exists(file, ec)) return false;
    std::string text;
    { std::ifstream in(file, std::ios::binary); std::getline(in, text); }
    fs::remove(file, ec);
    return !ec && ReadLink(text, out);
}

void ShowWindow() {
    int n = 0;
    SDL_Window** const windows = SDL_GetWindows(&n);
    if (windows && n > 0) {
        if (SDL_GetWindowFlags(windows[0]) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(windows[0]);
        SDL_RaiseWindow(windows[0]);
    }
    SDL_free(windows);
}

#if defined(_WIN32)
// The setup registers the links for the game it installs or builds. With RecompLauncher the game does it as well, naming the
// program the launcher starts (Setup.cs, Play), for a library that has been moved. Otherwise it only corrects links that lead to
// another copy or a folder that has been moved: they open the game that was played last. Without any (/nolinks) it adds none.
void RegisterLinks() {
    if (_wgetenv(L"WIICOMPILED_NO_POPUP") || _wgetenv(L"WIICOMPILED_HOME")) return;        // tests
    constexpr const wchar_t* kKey = L"Software\\Classes\\ffcconline";
    const std::wstring command = std::wstring(kKey) + L"\\shell\\open\\command";
    const wchar_t* const starter = _wgetenv(L"FFCC_STARTED_BY");
    std::wstring program(32768, 0);
    program.resize(GetModuleFileNameW(nullptr, program.data(), DWORD(program.size())));
    if (starter && *starter) program = starter;
    const std::wstring wanted = L"\"" + program + (starter && *starter ? L"\" /play \"%1\"" : L"\" \"%1\"");
    std::wstring now(32768, 0);
    DWORD size = DWORD(now.size() * sizeof(wchar_t));
    const bool any = RegGetValueW(HKEY_CURRENT_USER, command.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, now.data(), &size) == ERROR_SUCCESS;
    if (any ? wanted == now.c_str() : !(starter && *starter)) return;
    const auto set = [](const std::wstring& key, const wchar_t* name, const std::wstring& value) {
        return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    };
    set(kKey, nullptr, L"URL:FFCC Online") && set(kKey, L"URL Protocol", L"") &&
        set(std::wstring(kKey) + L"\\DefaultIcon", nullptr, L"\"" + program + L"\",0") && set(command, nullptr, wanted);
}
#endif

} // namespace FfccOnline

using namespace FfccOnline;

bool FfccLinkStart(int& argc, char** argv) {
    std::string text;
    if (argc == 2 && StartsWith(argv[1], kScheme)) {
        text = argv[1];
        argc = 1;                                        // the log shows the arguments, and a password may be in there
        std::error_code ec;
        if (const auto home = RuntimeConfigFile::ExecutableDirectory()) fs::current_path(*home, ec);      // a browser starts us somewhere else
    }
#if defined(_WIN32)
    const auto say = [](const wchar_t* what) { MessageBoxW(nullptr, what, L"FFCC Online", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND); };
    JoinLink link;
    if (!text.empty() && !ReadLink(text, link)) { say(L"This link does not lead to a caravan. Please try again from the web page."); return false; }
    // Held until the game ends. Copies with other save folders do not count.
    const std::wstring name = L"Local\\FFCCOnline-" + std::to_wstring(std::hash<std::wstring>()(RuntimeConfigFile::ApplicationDataDirectory().wstring()));
    static HANDLE running = CreateMutexW(nullptr, FALSE, name.c_str());
    const bool another = running && GetLastError() == ERROR_ALREADY_EXISTS;
    std::error_code ec;
    const fs::path file = LinkFile();
    if (!another) {
        RegisterLinks();
        fs::remove(file, ec);                            // left behind
        if (!text.empty()) g_first = link;
        return true;
    }
    if (text.empty()) return true;
    fs::path part = file;
    part += ".new";
    fs::create_directories(file.parent_path(), ec);      // not there before the first online game
    { std::ofstream out(part, std::ios::binary | std::ios::trunc); out << text << "\n"; }
    AllowSetForegroundWindow(ASFW_ANY);
    fs::rename(part, file, ec);
    if (ec) { fs::remove(part, ec); say(L"The link could not be passed to the running game."); return false; }
    for (int i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!fs::exists(file, ec)) return false;
    }
    if (fs::remove(file, ec)) say(L"The game is running but does not answer right now. Please try the link again in a moment.");
    return false;
#else
    JoinLink link;
    if (!text.empty() && ReadLink(text, link)) g_first = link;
    return true;
#endif
}

#endif
