// First start: the disc's files live in a "game" folder next to the program. When that is missing it is
// unpacked from the player's own disc image, found beside the program or chosen in a file dialog.
#include "ffcc_disc_setup.h"

#include "runtime_config.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#if defined(RECOMP_PROJECT_FFCC)
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#endif

namespace fs = std::filesystem;

namespace FfccDisc {
namespace {

#if FFCC_USA
constexpr const char* kGameId = "GCCE01";       // the American release
#elif FFCC_JAPAN
constexpr const char* kGameId = "GCCJGC";       // the Japanese release
#else
constexpr const char* kGameId = "GCCP01";       // the PAL release; the program is translated from that one
#endif
constexpr const wchar_t* kTitle = L"Final Fantasy Crystal Chronicles";

using Progress = std::function<bool(uint64_t done, uint64_t all)>;     // false: the player cancelled

bool IsUnpacked(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p / "files", ec) && fs::is_regular_file(p / "sys" / "fst.bin", ec);
}

uint32_t Big(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

struct Image {
    std::ifstream in;
    uint64_t size = 0;

    explicit Image(const fs::path& p) : in(p, std::ios::binary | std::ios::ate) {
        if (!in) throw std::runtime_error("The disc image could not be opened.");
        size = uint64_t(in.tellg());
    }
    std::vector<uint8_t> Read(uint64_t at, uint64_t count) {
        if (at > size || count > size - at) throw std::runtime_error("The disc image is cut off. Please make a new copy of your disc.");
        std::vector<uint8_t> b(static_cast<size_t>(count));
        in.seekg(std::streamoff(at));
        in.read(reinterpret_cast<char*>(b.data()), std::streamsize(count));
        if (!in) throw std::runtime_error("The disc image could not be read.");
        return b;
    }
};

std::string IdOf(const fs::path& p) {
    try {
        Image image(p);
        const auto b = image.Read(0, 0x20);
        if (Big(&b[0x1C]) != 0xC2339F3Du) return "";
        return std::string(reinterpret_cast<const char*>(b.data()), 6);
    } catch (const std::exception&) { return ""; }
}

void WriteFile(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    out.close();
    if (!out) throw std::runtime_error("The game's files could not be written. Is there enough free space (1.5 GB)?");
}

// The same layout as Dolphin's "Extract Entire Disc" and scripts/ffcc/extract_disc.py.
bool Unpack(const fs::path& iso, const fs::path& to, const Progress& progress) {
    Image image(iso);
    const auto boot = image.Read(0, 0x440);
    const uint32_t dolAt = Big(&boot[0x420]), fstAt = Big(&boot[0x424]), fstSize = Big(&boot[0x428]);
    fs::create_directories(to / "sys");
    fs::create_directories(to / "files");
    WriteFile(to / "sys" / "boot.bin", boot);
    WriteFile(to / "sys" / "bi2.bin", image.Read(0x440, 0x2000));
    const auto loader = image.Read(0x2440, 0x20);
    WriteFile(to / "sys" / "apploader.img", image.Read(0x2440, 0x20ull + Big(&loader[0x14]) + Big(&loader[0x18])));
    const auto header = image.Read(dolAt, 0x100);
    uint64_t dolEnd = 0x100;
    for (int i = 0; i < 18; ++i) {
        const uint32_t at = Big(&header[size_t(i) * 4]), count = Big(&header[0x90 + size_t(i) * 4]);
        if (at && count) dolEnd = std::max<uint64_t>(dolEnd, uint64_t(at) + count);
    }
    WriteFile(to / "sys" / "main.dol", image.Read(dolAt, dolEnd));

    const auto fst = image.Read(fstAt, fstSize);
    WriteFile(to / "sys" / "fst.bin", fst);
    const uint32_t count = fst.size() >= 12 ? Big(&fst[8]) : 0;
    if (count == 0 || uint64_t(count) * 12 > fst.size()) throw std::runtime_error("The disc image's file list is damaged.");
    const auto name = [&](uint32_t e) {
        std::string s;
        for (size_t at = size_t(count) * 12 + (Big(&fst[size_t(e) * 12]) & 0xFFFFFFu); at < fst.size() && fst[at]; ++at) s += char(fst[at]);
        if (s.empty() || s == "." || s == ".." || s.find_first_of("/\\:") != std::string::npos)
            throw std::runtime_error("The disc image's file list is damaged.");
        return s;
    };
    uint64_t all = 0, done = 0;
    for (uint32_t i = 1; i < count; ++i) if (!fst[size_t(i) * 12]) all += Big(&fst[size_t(i) * 12 + 8]);
    std::vector<std::pair<uint32_t, fs::path>> folders{{count, to / "files"}};
    for (uint32_t i = 1; i < count; ++i) {
        while (folders.size() > 1 && i >= folders.back().first) folders.pop_back();
        const uint8_t* e = &fst[size_t(i) * 12];
        const fs::path path = folders.back().second / name(i);
        if (e[0]) {
            fs::create_directories(path);
            folders.emplace_back(Big(e + 8), path);
            continue;
        }
        const uint32_t size = Big(e + 8);
        WriteFile(path, size ? image.Read(Big(e + 4), size) : std::vector<uint8_t>());
        done += size;
        if (!progress(done, all)) return false;
    }
    return true;
}

#if defined(_WIN32)
void Tell(const std::wstring& text) { MessageBoxW(nullptr, text.c_str(), kTitle, MB_OK | MB_ICONINFORMATION); }

fs::path Choose() {
    fs::path chosen;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, reinterpret_cast<void**>(&dialog)))) return chosen;
    const COMDLG_FILTERSPEC types[] = {{L"GameCube disc image (*.iso, *.gcm)", L"*.iso;*.gcm"}, {L"All files", L"*.*"}};
    dialog->SetFileTypes(2, types);
    dialog->SetTitle(L"Choose your own copy of the game's disc");
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) { chosen = path; CoTaskMemFree(path); }
        item->Release();
    }
    dialog->Release();
    return chosen;
}

struct ProgressWindow {
    IProgressDialog* window = nullptr;
    ProgressWindow() {
        if (FAILED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IProgressDialog, reinterpret_cast<void**>(&window)))) { window = nullptr; return; }
        window->SetTitle(kTitle);
        window->SetLine(1, L"Getting the game ready. This happens only once.", FALSE, nullptr);
        window->StartProgressDialog(nullptr, nullptr, PROGDLG_NORMAL | PROGDLG_AUTOTIME | PROGDLG_NOMINIMIZE, nullptr);
    }
    ~ProgressWindow() { if (window) { window->StopProgressDialog(); window->Release(); } }
    bool Step(uint64_t done, uint64_t all) {
        if (!window) return true;
        window->SetProgress64(done, all);
        return !window->HasUserCancelled();
    }
};
#endif

fs::path Beside(const fs::path& folder) {       // a disc image of the right game next to the program
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        std::wstring kind = e.path().extension().wstring();             // names may be in any script
        for (wchar_t& c : kind) if (c >= L'A' && c <= L'Z') c = wchar_t(c + 32);
        if ((kind == L".iso" || kind == L".gcm") && IdOf(e.path()) == kGameId) return e.path();
    }
    return {};
}

} // namespace

bool Prepare() {
    if (const fs::path set = RuntimeConfigFile::ResolvedDvdRoot(); !set.empty() && IsUnpacked(set)) return true;
    const auto program = RuntimeConfigFile::ExecutableDirectory();
    if (!program) return true;
    const bool quiet = std::getenv("WIICOMPILED_NO_POPUP") != nullptr;
    {
        std::error_code ec;
        if (const fs::path old = *program / "game"; fs::exists(old, ec) && !fs::remove(old, ec))         // an empty one may go
            throw std::runtime_error("The \"game\" folder next to this program is not complete: files of the disc are missing in it.\n\n"
                                     "Please delete or rename that folder, then start again to unpack your disc image once more.");
    }
    fs::path iso = Beside(*program);
#if defined(_WIN32)
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct Com { HRESULT r; ~Com() { if (SUCCEEDED(r)) CoUninitialize(); } } end{com};
    if (iso.empty() && !quiet) {
        Tell(L"Welcome! The game needs the files of your own disc, the one it was built from.\n\nPlease choose your disc image (.iso) next. Its files are unpacked once, into the \"game\" folder next to this program.");
        for (;;) {
            iso = Choose();
            if (iso.empty()) return false;
            const std::string id = IdOf(iso);
            if (id == kGameId) break;
            if (id.empty()) Tell(L"This is not a plain GameCube disc image. Compressed images (RVZ, GCZ, CISO) must be converted to ISO first, for example with Dolphin.");
            else if (id.compare(0, 3, "GCC") == 0) Tell(L"This is Crystal Chronicles from another region. This game was built from another one: pick that disc, or build the game again from this one.");
            else Tell(L"This is the disc of another game.");
        }
    }
#endif
    if (iso.empty()) return true;               // the disc code reports what is missing
    const fs::path to = *program / "game", part = *program / "game.unpacking";
    std::error_code ec;
    try {
        fs::remove_all(part, ec);
        bool done;
        {
#if defined(_WIN32)
            std::unique_ptr<ProgressWindow> window(quiet ? nullptr : new ProgressWindow);
            done = Unpack(iso, part, [&](uint64_t at, uint64_t all) { return !window || window->Step(at, all); });
#else
            done = Unpack(iso, part, [](uint64_t, uint64_t) { return true; });
#endif
        }
        if (!done) { fs::remove_all(part, ec); return false; }
        fs::rename(part, to);
        std::fprintf(stderr, "[disc] unpacked into the game folder\n");
    } catch (const std::exception& e) {
        fs::remove_all(part, ec);
        throw std::runtime_error(std::string("Getting the game ready failed. ") + e.what());
    }
    return true;
}

} // namespace FfccDisc
#endif
