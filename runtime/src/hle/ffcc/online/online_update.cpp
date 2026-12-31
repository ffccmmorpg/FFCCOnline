#include "online_update.h"
#include "online_client.h"
#include "runtime_log.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#endif

#if defined(RECOMP_PROJECT_FFCC)

namespace FfccOnline {
namespace {

// Never a draft or a pre-release. It answers with the address of that release, which ends in its tag; nothing else is read.
constexpr const char* kLatest = "https://github.com/ffccmmorpg/FFCCOnline/releases/latest";
std::mutex g_lock;
std::string g_newerGame;

bool ReadVersion(const std::string& version, unsigned (&out)[3]) {
    int end = 0;
    return version.size() < 15 && version.find_first_not_of("0123456789.") == std::string::npos &&
           std::sscanf(version.c_str(), "%4u.%4u.%4u%n", &out[0], &out[1], &out[2], &end) == 3 && size_t(end) == version.size();
}

#if defined(_WIN32)
// Loaded when it is needed, so that the game starts without it and the setup needs no further library to link it.
struct Http {
    HMODULE lib = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class F> F* Get(const char* name) const { return lib ? reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(lib, name))) : nullptr; }
#define FFCC_HTTP(name) decltype(::WinHttp##name)* name = Get<decltype(::WinHttp##name)>("WinHttp" #name)
    FFCC_HTTP(Open); FFCC_HTTP(SetTimeouts); FFCC_HTTP(CrackUrl); FFCC_HTTP(Connect); FFCC_HTTP(OpenRequest); FFCC_HTTP(SetOption);
    FFCC_HTTP(SendRequest); FFCC_HTTP(ReceiveResponse); FFCC_HTTP(QueryHeaders); FFCC_HTTP(ReadData); FFCC_HTTP(CloseHandle);
#undef FFCC_HTTP
    bool Ready() const { return Open && SetTimeouts && CrackUrl && Connect && OpenRequest && SetOption && SendRequest && ReceiveResponse && QueryHeaders && ReadData && CloseHandle; }
};
// The address it leads to, or with most > 0 what is there.
std::string AskWeb(const std::string& address, size_t most) {
    static const Http http;
    if (!http.Ready()) return "";
    const std::wstring url(address.begin(), address.end());
    wchar_t host[256] = {}, path[1024] = {}, to[1024] = {};
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host; parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path; parts.dwUrlPathLength = 1024;
    if (!http.CrackUrl(url.c_str(), 0, 0, &parts)) return "";
    std::string out;
    const HINTERNET session = http.Open(L"FFCCOnline", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) http.SetTimeouts(session, 8000, 8000, 8000, 8000);
    const HINTERNET line = session ? http.Connect(session, host, parts.nPort, 0) : nullptr;
    const HINTERNET ask = line ? http.OpenRequest(line, most ? L"GET" : L"HEAD", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                  parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    DWORD stay = WINHTTP_DISABLE_REDIRECTS, size = sizeof(to) - sizeof(wchar_t);
    const bool answered = ask && http.SetOption(ask, WINHTTP_OPTION_DISABLE_FEATURE, &stay, sizeof(stay)) &&
                          http.SendRequest(ask, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && http.ReceiveResponse(ask, nullptr);
    if (answered && most) {
        DWORD status = 0, got = 0, length = sizeof(status);
        bool whole = http.QueryHeaders(ask, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX) && status == 200;
        char part[4096];
        while (whole && (whole = http.ReadData(ask, part, sizeof(part), &got) && out.size() + got <= most) && got) out.append(part, got);
        if (!whole) out.clear();
    } else if (answered && http.QueryHeaders(ask, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, to, &size, WINHTTP_NO_HEADER_INDEX))
        for (const wchar_t* c = to; *c; ++c) out += *c < 128 ? char(*c) : '?';
    for (const HINTERNET h : {ask, line, session}) if (h) http.CloseHandle(h);
    return out;
}
#else
std::string AskWeb(const std::string&, size_t) { return ""; }    // only the Windows game asks
#endif

} // namespace

std::string Download(const std::string& address, size_t most) { return AskWeb(address, most); }

void LookForUpdate() {
    using Clock = std::chrono::steady_clock;
    static std::optional<Clock::time_point> asked;
    if (asked && Clock::now() - *asked < std::chrono::minutes(30)) return;
    asked = Clock::now();
    const char* const test = std::getenv("WIICOMPILED_LATEST");  // for tests: another address, or "off"
    const std::string address = test && *test ? test : kLatest;
    const char* const launcher = std::getenv("RECOMPLAUNCHER");  // brings every release itself
    if (address == "off" || (launcher && std::string(launcher) == "1" && !test)) return;
    std::thread([address] {
        const std::string to = AskWeb(address, 0), mark = "/releases/tag/v";
        const size_t at = to.find(mark);
        const std::string theirs = at == std::string::npos ? "" : to.substr(at + mark.size());
        unsigned a[3], b[3];
        if (!ReadVersion(theirs, a) || !ReadVersion(kVersion, b)) { RT_LOG(RT_TAG_OS) << "update: no answer about the latest release" << std::endl; return; }
        const bool newer = std::lexicographical_compare(b, b + 3, a, a + 3);
        RT_LOG(RT_TAG_OS) << "update: the latest release is " << theirs << (newer ? ", newer than this game" : "") << std::endl;
        std::lock_guard g(g_lock);
        g_newerGame = newer ? theirs : "";
    }).detach();
}

std::string NewerGame() { std::lock_guard g(g_lock); return g_newerGame; }

void OpenDownloads() {
    RT_LOG(RT_TAG_OS) << "update: opens " << kLatest << std::endl;
    if (std::getenv("WIICOMPILED_NO_POPUP")) return;             // tests leave the browser alone
    if (!SDL_OpenURL(kLatest)) RT_LOG(RT_TAG_OS) << "update: no browser: " << SDL_GetError() << std::endl;
}

} // namespace FfccOnline
#endif
