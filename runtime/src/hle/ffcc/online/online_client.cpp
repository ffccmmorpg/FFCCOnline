#include "guest_clock.h"
#include "../ffcc_rate.h"
#include "online_client.h"
#include "online_update.h"

#include "runtime_log.h"

#include <cstdio>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <io.h>
#include "runtime_config.h"
using Socket = SOCKET;
static constexpr Socket kNoSocket = INVALID_SOCKET;
static void CloseSocket(Socket s) { closesocket(s); }
static bool WouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void SetBlocking(Socket s, bool on) { u_long v = on ? 0 : 1; ioctlsocket(s, FIONBIO, &v); }
static constexpr int kSendFlags = 0;
#else
#include "runtime_config.h"
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
static constexpr Socket kNoSocket = -1;
static void CloseSocket(Socket s) { close(s); }
static bool WouldBlock() { return errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN; }
static void SetBlocking(Socket s, bool on) { const int f = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, on ? f & ~O_NONBLOCK : f | O_NONBLOCK); }
#ifdef MSG_NOSIGNAL
static constexpr int kSendFlags = MSG_NOSIGNAL;
#else
static constexpr int kSendFlags = 0;
#endif
#endif

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace FfccOnline {
// ---- the server version. It is the first thing a server hears; one of another version answers with its own and hangs up.
static ServerStatus::State Compare(const std::string& theirs) {
    if (theirs == kServerVersion) return ServerStatus::Online;
    unsigned a[3] = {}, b[3] = {};
    std::sscanf(theirs.c_str(), "%4u.%4u.%4u", &a[0], &a[1], &a[2]);
    std::sscanf(kServerVersion, "%4u.%4u.%4u", &b[0], &b[1], &b[2]);
    return std::lexicographical_compare(b, b + 3, a, a + 3) ? ServerStatus::OutdatedClient : ServerStatus::OutdatedServer;
}
static std::string VersionOf(const Json& status) {
    const std::string v = status["version"].Text().substr(0, 14);
    return v.find_first_not_of("0123456789.") == std::string::npos ? v : "";
}
std::string WhyNot(const ServerStatus& s) {
    const std::string mine = std::string("your game (v") + kVersion + ") is made for servers of version " + kServerVersion + ".";
    if (s.state == ServerStatus::OutdatedClient) return "Outdated client. This server has version " + s.version + ", and " + mine + " Please update the game.";
    if (s.state == ServerStatus::OutdatedServer) return "Outdated server. " + (s.version.empty() ? "It is from before version 0.3.0" : "It has version " + s.version) + ", and " + mine;
    return "";
}
namespace {

// ---- files
fs::path Folder() {
    const fs::path p = RuntimeConfigFile::ApplicationDataDirectory() / "online";
    std::error_code ec;
    fs::create_directories(p / "characters", ec);
    fs::create_directories(p / "caravans" / "backup", ec);
    return p;
}

bool SafeId(const std::string& s) {
    return !s.empty() && s.size() <= 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::vector<uint8_t> ReadAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

// Write beside the old file and swap, so a crash half-way never costs the old one.
bool WriteAll(const fs::path& p, const void* data, size_t size) {
    fs::path tmp = p;
    tmp += ".new";
#ifdef _WIN32
    FILE* const f = _wfopen(tmp.c_str(), L"wb");
#else
    FILE* const f = std::fopen(tmp.c_str(), "wb");
#endif
    if (!f) return false;
    bool good = std::fwrite(data, 1, size, f) == size && std::fflush(f) == 0;
#ifdef _WIN32
    good = good && _commit(_fileno(f)) == 0;                  // really on the disk before it takes the old one's place
#else
    good = good && fsync(fileno(f)) == 0;
#endif
    good = std::fclose(f) == 0 && good;
    std::error_code ec;
    if (!good) { fs::remove(tmp, ec); return false; }
    for (int i = 0; i < 6; ++i) {                             // a virus scanner may hold the old one for a moment
        fs::rename(tmp, p, ec);
        if (!ec) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

bool ReadJson(const fs::path& p, Json& out) {
    const std::vector<uint8_t> raw = ReadAll(p);
    return Json::Parse(std::string(raw.begin(), raw.end()), out);
}
bool WriteJson(const fs::path& p, const Json& j) { const std::string s = j.Dump(); return WriteAll(p, s.data(), s.size()); }

// ---- sockets
bool StartSockets() {
#ifdef _WIN32
    static const bool ok = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    return ok;
#else
    return true;
#endif
}

void SplitAddress(const std::string& address, std::string& host, std::string& port) {
    host = address;
    port = std::to_string(kDefaultPort);
    const size_t colon = address.rfind(':');
    if (!address.empty() && address[0] == '[') {                       // [::1]:27440
        const size_t close = address.find(']');
        if (close == std::string::npos) return;
        host = address.substr(1, close - 1);
        if (close + 2 < address.size() && address[close + 1] == ':') port = address.substr(close + 2);
    } else if (colon != std::string::npos && address.find(':') == colon) {
        host = address.substr(0, colon);
        port = address.substr(colon + 1);
    }
}

bool OnThisPc(const sockaddr* a) {
    if (a->sa_family == AF_INET) return (ntohl(reinterpret_cast<const sockaddr_in*>(a)->sin_addr.s_addr) >> 24) == 127;
    return a->sa_family == AF_INET6 && IN6_IS_ADDR_LOOPBACK(&reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr);
}

// A connection that speaks one JSON object per line.
class Line {
public:
    ~Line() { Close(); }
    void Close() { if (m_socket != kNoSocket) CloseSocket(m_socket); m_socket = kNoSocket; m_in.clear(); }
    bool Open() const { return m_socket != kNoSocket; }

    bool Dial(const std::string& address) {
        Close();
        if (!StartSockets()) return false;
        std::string host, port;
        SplitAddress(address, host, port);
        addrinfo hints{}, *found = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0) return false;
        for (addrinfo* a = found; a && !Open(); a = a->ai_next) {
            if ((GuestClock::EverFaster() || std::getenv("WIICOMPILED_BOT_PREPARED")) && !OnThisPc(a->ai_addr)) continue;      // a faster clock or a made-up character is for a server on this PC: others play on the rest
            Socket s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == kNoSocket) continue;
            SetBlocking(s, false);
            bool up = ::connect(s, a->ai_addr, socklen_t(a->ai_addrlen)) == 0;
            if (!up && WouldBlock()) {
                fd_set w, e;
                FD_ZERO(&w); FD_SET(s, &w); FD_ZERO(&e); FD_SET(s, &e);
                timeval tv{4, 0};
                if (select(int(s) + 1, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w)) {
                    int err = 0;
                    socklen_t len = sizeof(err);
                    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
                    up = err == 0;
                }
            }
            if (up) {
                const int one = 1;
                setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
                m_socket = s;
            } else CloseSocket(s);
        }
        freeaddrinfo(found);
        return Open();
    }

    bool Send(const Json& j) {
        const std::string s = j.Dump() + "\n";
        const auto until = Clock::now() + std::chrono::seconds(10);
        for (size_t at = 0; at < s.size();) {
            const auto n = ::send(m_socket, s.data() + at, int(s.size() - at), kSendFlags);
            if (n > 0) { at += size_t(n); continue; }
            if (n == 0 || !WouldBlock() || Clock::now() > until) { Close(); return false; }
            Wait(50, true);
        }
        return true;
    }

    // 1: got a message, 0: nothing yet, -1: the connection is gone.
    int Receive(Json& out, int waitMs) {
        const auto until = Clock::now() + std::chrono::milliseconds(waitMs);
        for (;;) {
            const size_t nl = m_in.find('\n');
            if (nl != std::string::npos) {
                const std::string line = m_in.substr(0, nl);
                m_in.erase(0, nl + 1);
                if (Json::Parse(line, out) && out.IsObject()) return 1;
                continue;                                    // not for us; the next one may be
            }
            if (!Open() || m_in.size() > 4u * 1024 * 1024) { Close(); return -1; }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
            if (!Wait(int(std::max<int64_t>(left, 0)), false)) return 0;
            char buf[16384];
            const auto n = ::recv(m_socket, buf, sizeof(buf), 0);
            if (n > 0) m_in.append(buf, size_t(n));
            else if (n == 0 || !WouldBlock()) { Close(); return -1; }
        }
    }

private:
    bool Wait(int ms, bool toWrite) {
        fd_set set;
        FD_ZERO(&set); FD_SET(m_socket, &set);
        timeval tv{ms / 1000, (ms % 1000) * 1000};
        return select(int(m_socket) + 1, toWrite ? nullptr : &set, toWrite ? &set : nullptr, nullptr, &tv) > 0;
    }
    Socket m_socket = kNoSocket;
    std::string m_in;
};

// The caravan's options, as copies and the server's lists have them.
constexpr const char* kOptionNames[] = {"prizes", "loot", "limit", "moogle", "circle", "pace"};
void ReadOptions(const Json& j, Caravan& c) {
    c.prizes = int(j["prizes"].Int()) & 1; c.loot = int(j["loot"].Int()) & 1; c.limit = int(std::clamp<int64_t>(j["limit"].Int(4), 2, 4)); c.moogle = j["moogle"].Int(1) != 0;
    c.circle = int(std::clamp<int64_t>(j["circle"].Int(100), 100, kWidestCircle)); c.pace = int(std::clamp<int64_t>(j["pace"].Int(100), 100, 200));
}
Json& WriteOptions(Json& j, const Caravan& c) {
    return j.Set("prizes", c.prizes).Set("loot", c.loot).Set("limit", c.limit).Set("moogle", c.moogle ? 1 : 0).Set("circle", c.circle).Set("pace", c.pace);
}
bool OtherOptions(const Json& copy, const Caravan& c) {
    Caravan has;
    ReadOptions(copy, has);
    return has.prizes != c.prizes || has.loot != c.loot || has.limit != c.limit || has.moogle != c.moogle || has.circle != c.circle || has.pace != c.pace;
}

Caravan ReadCaravan(const Json& j) {
    Caravan c;
    c.door = j["id"].Text(); c.name = j["name"].Text(); c.out = j["out"].Text(); c.head = j["head"].Text(); c.where = j["where"].Text(); c.onMap = j["map"].True();
    if (c.where.size() > 15 || c.where.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) c.where.clear();
    if (c.where == "ff44_1") { c.where.clear(); c.opening = true; }      // nowhere one could follow them to
    c.crest = int(j["crest"].Int()) & 3; ReadOptions(j, c); c.online = int(j["online"].Int()); c.members = int(j["members"].Int());
    c.players = int(std::clamp<int64_t>(j["players"].Int(-1), -1, 99)); c.choosing = int(std::clamp<int64_t>(j["choosing"].Int(), 0, 99));
    c.party = int(j["party"].Int()); c.year = int(j["year"].Int(1)); c.played = j["played"].Int(); c.locked = j["locked"].True();
    return c;
}
std::vector<Member> ReadMembers(const Json& j) {
    std::vector<Member> out;
    for (const Json& m : j.Items()) {
        out.push_back({m["name"].Text(), int(m["tribe"].Int()) & 3, int(m["gender"].Int()) & 1, int(m["look"].Int()) & 3,
                       int(m["trade"].Int()) & 7, m["online"].True(), m["out"].True(), int(std::clamp<int64_t>(m["n"].Int(1), 1, 4)), {}});
        out.back().head = m["head"].True();
        out.back().id = m["id"].Text();
        out.back().ready = int(std::clamp<int64_t>(m["b"].Int(), 0, 3));
        for (const Json& o : m["mates"].Items())
            if (out.back().mates.size() < 3) out.back().mates.push_back({o["name"].Text(), int(o["tribe"].Int()) & 3, int(o["gender"].Int()) & 1, int(o["look"].Int()) & 3});
    }
    return out;
}

// ---- the caravans on this PC. A copy is what the server calls one: name, crest, password key, members and progress.
constexpr size_t kMaxHistory = 1000, kMaxSave = 64 * 1024, kMaxMembers = 64;          // as the server's
fs::path CopyFile(const std::string& id) { return Folder() / "caravans" / (id + ".json"); }
fs::path UnsentFile(const std::string& id) { return Folder() / "caravans" / (id + ".unsent"); }
bool GoodId(const std::string& id) { return id.size() == 32 && SafeId(id); }
bool GoodStamp(const std::string& s) { return s.size() == 16 && SafeId(s); }

// Whether this is a caravan at all. Nothing that a server sends reaches a file, or a file's name, without this.
bool GoodCopy(const Json& c) {
    const std::string stamp = c["stamp"].Text(), key = c["key"].Text(), salt = c["salt"].Text(), name = c["name"].Text();
    const std::vector<Json>& history = c["history"].Items();
    if (!GoodId(c["id"].Text()) || name.empty() || name.size() > 14 || history.size() > kMaxHistory || c["members"].Items().size() > kMaxMembers) return false;
    if ((!key.empty() && (key.size() != 64 || !SafeId(key))) || (!salt.empty() && (salt.size() != 32 || !SafeId(salt)))) return false;
    if (std::any_of(history.begin(), history.end(), [](const Json& h) { return !h.Text().empty() && !GoodStamp(h.Text()); })) return false;
    std::vector<uint8_t> data;
    if (c["data"].Text().size() > kMaxSave * 4 / 3 + 4 || !FromBase64(c["data"].Text(), data)) return false;
    return stamp.empty() ? data.empty() : GoodStamp(stamp) && !data.empty();
}
Caravan FromCopy(const Json& copy) {
    Caravan c;
    c.id = copy["id"].Text(); c.door = DoorOf(c.id); c.name = copy["name"].Text(); c.crest = int(copy["crest"].Int()) & 3;
    ReadOptions(copy, c);
    c.members = int(copy["members"].Items().size()); c.year = int(copy["year"].Int(1)); c.played = copy["played"].Int(); c.unsaved = copy["data"].Text().empty();
    c.locked = !copy["key"].Text().empty();
    return c;
}
// Whether `later` goes on from the save that `earlier` is at.
bool Follows(const Json& later, const Json& earlier) {
    const std::string at = earlier["stamp"].Text();
    if (at.empty() || at == later["stamp"].Text()) return true;
    const std::vector<Json>& h = later["history"].Items();
    return std::any_of(h.begin(), h.end(), [&](const Json& s) { return s.Text() == at; });
}
bool PutAway(const Json& copy) {
    if (copy["stamp"].Text().empty()) return true;                       // nothing played yet
    if (!GoodId(copy["id"].Text())) return false;
    if (!GoodCopy(copy)) return WriteJson(Folder() / "caravans" / "backup" / (copy["id"].Text() + "-damaged.json"), copy);
    return WriteJson(Folder() / "caravans" / "backup" / (copy["id"].Text() + "-" + copy["stamp"].Text() + ".json"), copy);
}
// Besides, the version that each day began with, for the last week of playing: whatever a server or a friend's PC sends,
// it cannot take more than a day.
void KeepDay(const Json& old) {
    if (old["stamp"].Text().empty() || !GoodCopy(old)) return;
    const std::time_t now = std::time(nullptr);
    char day[16] = "";
    if (const std::tm* const t = std::localtime(&now)) std::strftime(day, sizeof(day), "%Y%m%d", t);
    const std::string begins = old["id"].Text() + "-day-";
    const fs::path folder = Folder() / "caravans" / "backup", file = folder / (begins + day + ".json");
    std::error_code ec;
    if (fs::exists(file, ec) || !WriteJson(file, old)) return;
    std::vector<fs::path> days;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        const fs::path name = e.path().filename();
        if (name.native().size() == begins.size() + 13 && std::equal(begins.begin(), begins.end(), name.native().begin())) days.push_back(e.path());
    }
    std::sort(days.begin(), days.end());
    for (size_t i = 0; i + 7 < days.size(); ++i) fs::remove(days[i], ec);
}
bool ReadCopy(const std::string& id, Json& copy) {
    if (!GoodId(id)) return false;
    Json unsent;
    const bool known = ReadJson(CopyFile(id), copy) && copy["id"].Text() == id && !copy["name"].Text().empty();
    if (!ReadJson(UnsentFile(id), unsent) || unsent["id"].Text() != id || !GoodCopy(unsent)) return known;
    // Progress that never reached the server is still the newest there is, unless the caravan has gone on from it.
    std::error_code ec;
    if (known && copy["stamp"].Text() != unsent["stamp"].Text() && Follows(copy, unsent)) { fs::remove(UnsentFile(id), ec); return true; }
    if (known && !Follows(unsent, copy) && !PutAway(copy)) { copy = unsent; return true; }
    if (WriteJson(CopyFile(id), unsent)) fs::remove(UnsentFile(id), ec);
    copy = unsent;
    return true;
}
// The newest version of a caravan becomes this PC's; what it does not continue is not thrown away.
bool Keep(Json& copy) {
    Json old;
    const std::string id = copy["id"].Text();
    if (!GoodCopy(copy)) return false;
    if (ReadJson(CopyFile(id), old)) {
        const bool other = old["stamp"].Text() != copy["stamp"].Text();
        if (!Follows(copy, old) || (!other && old["data"].Text() != copy["data"].Text())) { if (!PutAway(old)) return false; }
        else if (other) KeepDay(old);
        for (const char* rule : kOptionNames) if (copy[rule].IsNull() && !old[rule].IsNull()) copy.Set(rule, old[rule].Int());        // an older server leaves them out
    }
    return WriteJson(CopyFile(id), copy);
}

// ---- characters in a scene. Other players are strangers: nothing they send is taken at face value.
Json WriteActor(const Actor& a) {
    Json j = Json::List();
    for (const float v : {float(a.slot), float(a.model), float(a.variant), a.x * 100, a.y * 100, a.z * 100, a.turn * 1000, a.scale * 1000})
        j.Add(int64_t(std::llround(v)));
    j.Add(a.motion);
    for (const float v : {float(a.motionOf), float(a.motionFlags), a.frame * 100, float(a.weapon), float(a.weaponVariant), float(a.shield)})
        j.Add(int64_t(std::llround(v)));
    j.Add(int64_t(a.parts)); j.Add(a.hp); j.Add(a.maxHp); j.Add(a.name); j.Add(int(a.menu)); j.Add(a.worn);
    return j;
}
bool ReadActor(const Json& j, Actor& a) {
    const std::vector<Json>& v = j.Items();
    if (v.size() < 19) return false;
    const auto number = [&](size_t i, int64_t low, int64_t high) { return std::clamp<int64_t>(v[i].Int(), low, high); };
    a.slot = int(number(0, 0, 3)); a.model = int(number(1, 0, 999)); a.variant = int(number(2, 0, 9));
    a.x = float(number(3, -100000000, 100000000)) / 100; a.y = float(number(4, -100000000, 100000000)) / 100;
    a.z = float(number(5, -100000000, 100000000)) / 100;
    a.turn = float(number(6, -100000, 100000)) / 1000; a.scale = float(number(7, 50, 4000)) / 1000;
    a.motion = v[8].Text();
    a.motionOf = int(number(9, 0, 999)); a.motionFlags = int(number(10, 0, 7)); a.frame = float(number(11, -10000000, 1000000000)) / 100;
    a.weapon = int(number(12, 0, 999)); a.weaponVariant = int(number(13, 0, 9)); a.shield = int(number(14, 0, 999));
    a.parts = uint32_t(number(15, 0, 0xFFFFFFFFll)); a.hp = int(number(16, 0, 999)); a.maxHp = int(number(17, 0, 999));
    for (const char c : v[18].Text()) if (a.name.size() < 7 && uint8_t(c) >= 0x20) a.name += c;
    a.menu = v.size() > 19 && v[19].Int() != 0;
    a.worn = v.size() > 20 ? int(number(20, 0, 999)) : 0;
    if (a.motion.size() > 15) return false;
    for (const char c : a.motion) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;   // part of a file name
    return a.model > 0;
}

// ---- the session: one thread owns the connection and works through the menu's requests
struct Session {
    std::mutex lock;
    std::condition_variable wake;
    std::deque<std::function<void()>> jobs;
    View view;
    std::thread thread;
    bool stop = false;

    // Only the session thread touches these. It changes caravanId and held, and the caravan's files, under `files`: the
    // game thread stores progress itself (StoreProgress). Never take `lock` first and then `files`.
    std::mutex files;
    Line line;
    std::string address, caravanId, door;
    Json held;                        // this PC's version of the joined caravan
    Json pending;                     // under `files`: stored, but not with the server yet
    bool pendingAway = false;         // some of that was played while cut off
    Json theirs;                      // the version that is open on the server, while the player chooses
    Character who;
    bool out = false;                 // this player is travelling with the caravan
    int build = 0;                    // the server's; it hangs up on whoever asks for something it does not know
    int here = 1;                     // under the lock: players on this PC
    Json myself;                      // under the lock: the next "at"
    bool myselfNew = false;
    Json mates;                       // under the lock: the other players on this PC, told once and after coming back
    int ready = 0;
    bool matesNew = false;
    Scene scene;                      // under the lock
    Journeys journeys;                // under the lock
    std::deque<Json> tells;           // under the lock
    std::vector<Told> told;           // under the lock
    Clock::time_point lastPing{}, retryAt{};
    Clock::time_point heard{};        // under the lock: when the server last said something

    void Hold(Json copy) { std::lock_guard g(files); held = std::move(copy); }
    bool KeepHeld() { std::lock_guard g(files); return Keep(held); }
    void Heard() { std::lock_guard g(lock); heard = Clock::now(); }

    ~Session() { { std::lock_guard g(lock); stop = true; } wake.notify_all(); if (thread.joinable()) thread.join(); }

    void Post(std::function<void()> job) {
        std::lock_guard g(lock);
        if (!thread.joinable()) thread = std::thread([this] { Run(); });
        jobs.push_back(std::move(job));
        wake.notify_all();
    }

    void Notice(const Json& m) {
        if (m["ev"].Text() == "progress") {
            if (caravanId.empty() || m["copy"]["id"].Text() != caravanId || !GoodCopy(m["copy"])) return;
            theirs = m["copy"];
            if (out) { Hold(theirs); if (!KeepHeld()) Trouble("The caravan's new progress could not be saved to this PC!"); std::lock_guard g(lock); ++view.heard; }      // everybody who travels has the newest version
            return;
        }
        if (m["ev"].Text() == "members") NewOptions(ReadCaravan(m["caravan"]));
        std::lock_guard g(lock);
        if (m["ev"].Text() == "members") { view.members = ReadMembers(m["members"]); view.levels.clear();
            for (const Json& l : m["levels"].Items()) if (const std::vector<Json>& v = l.Items(); v.size() >= 2) view.levels[v[0].Text()] = int(std::clamp<int64_t>(v[1].Int(), 1, 4));
            view.caravan = ReadCaravan(m["caravan"]); view.caravan.id = caravanId; }
        if (m["ev"].Text() == "seen") {
            const std::vector<Traveller> before = scene.area == m["a"].Text() ? std::exchange(scene.others, {}) : std::vector<Traveller>();
            scene.area = m["a"].Text(); scene.me = m["me"].Text(); scene.host = m["host"].Text(); scene.caravan = door;
            scene.hostName = m["hn"].Text(); scene.friends = int(m["n"].Int(1));
            scene.others.clear();
            for (const Json& o : m["p"].Items()) {
                Traveller t;
                t.id = o["id"].Text(); t.caravan = o["c"].Text(); t.time = o["t"].Int();
                if (t.time >= kThirty) { t.time -= kThirty; t.rate = 30; }
                for (const Json& p : o["p"].Items()) { Actor a; if (t.actors.size() < 4 && ReadActor(p, a)) t.actors.push_back(std::move(a)); }
                if (!t.actors.empty()) t.fell = std::none_of(t.actors.begin(), t.actors.end(), [](const Actor& a) { return a.hp > 0; });
                else for (const Traveller& b : before) if (b.id == t.id) t.fell = b.fell;
                if (!t.id.empty() && t.id.size() <= 16 && scene.others.size() < 64) scene.others.push_back(std::move(t));
            }
            ++scene.serial;
        }
        if (m["ev"].Text() == "map") {
            journeys = Journeys();
            for (const Json& row : m["c"].Items()) {
                Journeying j;
                j.door = row["c"].Text(); j.name = row["n"].Text(); j.scene = row["w"].Text();
                if (const std::vector<Json>& v = row["m"].Items(); v.size() == 6) {
                    j.seen = true;
                    j.cart = {float(v[0].Int()) / 10, float(v[1].Int()) / 10, float(v[2].Int()) / 10, float(v[3].Int()) / 100, v[4].Int() != 0, int(v[5].Int())};
                }
                if (!j.door.empty() && j.door.size() <= 16 && j.name.size() <= 14 && journeys.others.size() < 24) journeys.others.push_back(std::move(j));
            }
            journeys.players = m["h"].Numbers();
        }
        if (m["ev"].Text() == "told" && told.size() < 1000) told.push_back({m["from"].Text(), std::make_shared<const Json>(m["m"]), m["from"].Text() == scene.host});
        // Not back in by itself: that would throw the other one out. What is played from here on stays on this PC.
        if (m["ev"].Text() == "bye") { view.joined = false; view.trouble = m["why"].Text().substr(0, 100); out = false; view.away = false; }
    }
    // The host has changed them: this PC's copy follows, and so does progress that is still waiting to be sent.
    void NewOptions(const Caravan& c) {
        std::lock_guard f(files);
        if (caravanId.empty() || held["id"].Text() != caravanId || !OtherOptions(held, c)) return;
        WriteOptions(held, c);
        Json own;
        if (out) { if (!Keep(held)) Trouble("The caravan's options could not be saved to this PC!"); }
        else if (ReadJson(CopyFile(caravanId), own) && own["id"].Text() == caravanId && !WriteJson(CopyFile(caravanId), WriteOptions(own, c)))       // still in camp: the progress is not ours yet
            Trouble("The caravan's options could not be saved to this PC!");
        if (!pending.IsObject()) return;
        WriteOptions(pending, c);
        WriteJson(UnsentFile(caravanId), pending);
    }
    void Trouble(const std::string& what) { std::lock_guard g(lock); view.trouble = what; }

    // Send a request and wait for its answer; notices that arrive in between are handled on the way.
    bool Ask(const Json& request, Json& reply) {
        if (line.Open() && line.Send(request)) {
            lastPing = Clock::now();
            const auto until = lastPing + std::chrono::seconds(10);
            while (Clock::now() < until) {
                const int got = line.Receive(reply, 250);
                if (got < 0) break;
                if (got == 0) continue;
                Heard();
                if (reply["ev"].Text().empty()) return true;
                Notice(reply);
            }
        }
        line.Close();
        Lost();
        reply = Json();
        reply.Set("error", "The connection to the server was lost.");
        return false;
    }

    void Lost() { std::lock_guard g(lock); view.connected = false; tells.clear(); told.clear(); journeys = Journeys(); { const uint64_t n = scene.serial; scene = Scene(); scene.serial = n + 1; } view.away = out; }

    bool Prove(Json& request, const std::string& own, const std::string& password, Result& r) {
        if (own.empty() && password.empty()) return true;
        Json challenge;
        Ask(Json().Set("op", "challenge").Set("id", door), challenge);
        if (!challenge["ok"].True()) { r.error = challenge["error"].Text(); return false; }
        const std::string salt = challenge["salt"].Text();
        if (!salt.empty()) request.Set("proof", PasswordProof(own.empty() ? PasswordKey(password, salt) : own, challenge["nonce"].Text()));
        return true;
    }

    // Bring this PC's version along (if there is one) and enter. Afterwards `theirs` is the version that is open.
    bool Join(const Character& c, const std::string& password, Result& r) {
        Json reply;
        const bool member = !held["id"].Text().empty();
        if (member) {
            Ask(Json().Set("op", "open").Set("copy", held), reply);
            if (!reply["ok"].True()) { r.error = reply["error"].Text(); return false; }
        }
        Json who_;
        who_.Set("uid", c.uid).Set("name", c.name).Set("tribe", c.tribe).Set("gender", c.gender).Set("look", c.look).Set("trade", c.trade);
        Json request;
        request.Set("op", "join").Set("id", door).Set("member", who_);
        if (out) { std::lock_guard g(lock); request.Set("n", here); }
        if (!Prove(request, held["key"].Text(), password, r)) return false;
        Ask(request, reply);
        if (!reply["ok"].True()) { r.error = reply["error"].Text(); return false; }
        if (!reply["joined"].True()) { r.state = Result::NeedPassword; return false; }
        theirs = reply["copy"];
        const std::string id = theirs["id"].Text();
        if (!GoodCopy(theirs) || DoorOf(id) != door || (member && id != caravanId)) { r.error = "The caravan is damaged."; line.Close(); Lost(); return false; }
        { std::lock_guard f(files); caravanId = id; }
        who = c;
        std::lock_guard g(lock);
        view.joined = true;
        matesNew = true;
        view.trouble.clear();
        view.caravan = ReadCaravan(reply["caravan"]);
        view.caravan.id = id;
        view.members = ReadMembers(reply["members"]);
        view.me = reply["me"].Text();
        return true;
    }

    void Forget() { std::lock_guard f(files); caravanId.clear(); door.clear(); held = theirs = pending = Json(); pendingAway = false; }
    bool OthersOut() { std::lock_guard g(lock); return view.caravan.party > 0; }

    // Send stored progress. Returns false when it must be tried again later.
    bool SendUnsent() {
        Json mine;
        bool away = false;
        { std::lock_guard f(files); mine = pending; away = pendingAway; }
        if (caravanId.empty() || !mine.IsObject()) return true;
        Json reply;
        if (!Ask(Json().Set("op", "save").Set("stamp", mine["stamp"]).Set("history", mine["history"]).Set("year", mine["year"])
                       .Set("played", mine["played"]).Set("data", mine["data"]), reply)) return false;
        bool safe = true, last = true;
        const bool theirsNow = reply["ok"].True() && !reply["kept"].True();
        {
            std::lock_guard f(files);
            // Somebody else leads: the world is theirs to store. This player's characters are saved here already, and what
            // was played while cut off is put away.
            if (theirsNow) safe = !away || PutAway(mine);
            // Taken in; or the caravan went on elsewhere, and this version is played when this player opens the caravan.
            else { held = mine; safe = Keep(held); }
            last = pending["stamp"].Text() == mine["stamp"].Text();            // else the game has stored again meanwhile
            if (last) {
                std::error_code ec;
                if (safe) fs::remove(UnsentFile(caravanId), ec);                // never the only copy
                pending = Json(); pendingAway = false;
            }
        }
        if (!theirsNow) {
            RT_LOG(RT_TAG_OS) << "online: caravan progress " << (reply["ok"].True() ? "stored" : "refused: " + reply["error"].Text()) << std::endl;
        }
        std::lock_guard g(lock);
        if (last) view.unsent = 0;
        if (!safe) view.trouble = "The caravan's progress could not be saved to this PC!";
        else if (!reply["ok"].True()) view.trouble = reply["error"].Text();
        else if (theirsNow && away) view.trouble = "What you saved while cut off is put away in caravans/backup.";
        else if (reply["kept"].True()) { view.leader.clear(); ++view.stored; }
        else view.leader = reply["leader"].Text();
        return true;
    }

    // Back after a dropped connection, in the middle of a journey. The game goes on from what it has, so a newer version
    // on the server only counts when friends are out with it: theirs is the world this player walks back into.
    bool ComeBack() {
        Result r;
        Json hello;
        if (!line.Dial(address) || !Ask(Json().Set("op", "status").Set("v", kServerVersion), hello)) return false;
        ServerStatus there;
        there.version = VersionOf(hello);
        there.state = hello["ok"].True() ? Compare(there.version) : ServerStatus::Online;
        if (const std::string why = WhyNot(there); !why.empty()) { Trouble(why); return false; }      // updated meanwhile
        build = std::atoi(hello["build"].Text().c_str());
        if (!Join(who, "", r)) return false;
        if (OthersOut() && Follows(theirs, held)) { Hold(theirs); KeepHeld(); }
        return SendUnsent();
    }

    void Idle() {
        Json m;
        if (line.Open()) {
            int got = 0;
            for (int i = 0; i < 100 && (got = line.Receive(m, 0)) > 0; ++i) { Heard(); Notice(m); }
            Json at;
            std::deque<Json> send;
            { std::lock_guard g(lock); if (std::exchange(myselfNew, false)) { at = myself; if (std::exchange(matesNew, false)) at.Set("w", mates).Set("b", ready); } send.swap(tells); }
            for (const Json& t : send) if (got >= 0 && !line.Send(Json().Set("op", "tell").Set("m", t))) got = -1;     // first: they belong to where we still are
            if (got >= 0 && at.IsObject() && !line.Send(at)) got = -1;
            if (got < 0) Lost();
            else if (Clock::now() - lastPing > std::chrono::seconds(out ? 3 : 8)) Ask(Json().Set("op", "ping"), m);
        } else if (out && !address.empty() && Clock::now() > retryAt) {
            // Dropped in the middle of a journey: get back in quietly, then send what is waiting.
            retryAt = Clock::now() + std::chrono::seconds(10);
            // Refused when a friend has become the host meanwhile and is still in camp: try again until they set out.
            if (ComeBack() && Ask(Json().Set("op", "setout"), m) && m["ok"].True()) {
                { std::lock_guard g(lock); view.connected = true; view.away = false; heard = Clock::now(); }
                RT_LOG(RT_TAG_OS) << "online: connected again" << std::endl;
            } else line.Close();                             // refused, perhaps for now only: try again
        }
    }

    void Run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock g(lock);
                wake.wait_for(g, std::chrono::milliseconds(out ? 10 : 100), [this] { return stop || !jobs.empty() || (line.Open() && (myselfNew || !tells.empty())); });
                if (!jobs.empty()) { job = std::move(jobs.front()); jobs.pop_front(); }
                else if (stop) break;
            }
            if (job) job(); else Idle();
        }
        line.Close();
    }
};

Session& Current() { static Session s; return s; }

// Runs `work` on the session thread; it fills in the result, which the menu then sees all at once.
Pending Start(std::function<void(Session&, Result&)> work) {
    auto shared = std::make_shared<Result>();
    Current().Post([shared, work] {
        Session& s = Current();
        Result r;
        r.state = Result::Failed;
        work(s, r);
        if (r.state == Result::Failed && r.error.empty()) r.error = "The server gave no answer.";
        std::lock_guard g(s.lock);
        *shared = std::move(r);
    });
    return shared;
}

std::mutex g_statusLock;
struct Check { ServerStatus status; bool running = false; };
std::map<std::string, Check> g_status;

} // namespace

// ---------------------------------------------------------------- files
namespace {
// Our servers as they are today: the list of the newest source, so that a new one appears without a new game. The last answer is kept.
constexpr const char* kServerList = "https://raw.githubusercontent.com/ffccmmorpg/FFCCOnline/main/projects/ffcc/servers.txt";
constexpr size_t kMostServers = 50;
std::mutex g_listLock;
std::optional<std::vector<SavedServer>> g_today;
int g_listNumber = 0;

std::vector<SavedServer> ReadServers(std::istream& f) {
    std::vector<SavedServer> out;
    const auto trim = [](const std::string& s) {
        const size_t a = s.find_first_not_of(" \t\r\xEF\xBB\xBF");
        return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
    };
    for (std::string line; std::getline(f, line) && out.size() < kMostServers;) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        const std::string address = trim(eq == std::string::npos ? line : line.substr(eq + 1));
        if (!address.empty()) out.push_back({eq == std::string::npos ? "" : trim(line.substr(0, eq)), address, true});
    }
    return out;
}
std::vector<SavedServer> ReadToday(const std::string& text) {        // it came over the internet: only what looks like a server
    std::istringstream in(text);
    std::vector<SavedServer> list = ReadServers(in);
    std::erase_if(list, [](const SavedServer& s) {
        return s.name.empty() || s.name.size() > 24 || s.address.size() > 48 || std::any_of(s.name.begin(), s.name.end(), [](char c) { return c < 32 || c > 126; }) ||
               s.address.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-:") != std::string::npos;
    });
    return list;
}
bool Ours(const std::string& address) {
    const std::string host = address.substr(0, address.find(':')), start = "ffcconline", end = ".duckdns.org";
    return host.size() >= start.size() + end.size() && host.starts_with(start) && host.ends_with(end);
}
std::vector<SavedServer> ServersInFile() {
    const char* home = std::getenv("WIICOMPILED_HOME");              // tests bring their own
    const auto program = home && *home ? std::optional<fs::path>(home) : RuntimeConfigFile::ExecutableDirectory();
    if (!program) return {};
    std::ifstream f(*program / "servers.txt");
    return ReadServers(f);
}
bool AnyOfOurs(const std::vector<SavedServer>& list) { return std::any_of(list.begin(), list.end(), [](const SavedServer& s) { return Ours(s.address); }); }
} // namespace

std::vector<SavedServer> BundledServers() {
    std::vector<SavedServer> out = ServersInFile();
    // An update of the game leaves the file alone, so it may be old. A file with only somebody else's servers stays as it is.
    if (!AnyOfOurs(out)) return out;
    std::lock_guard g(g_listLock);
    if (!g_today) {
        Json kept;
        g_today = ReadJson(Folder() / "our-servers.json", kept) ? ReadToday(kept["list"].Text()) : std::vector<SavedServer>();
    }
    if (g_today->empty()) return out;
    std::erase_if(out, [](const SavedServer& s) { return Ours(s.address) || std::any_of(g_today->begin(), g_today->end(), [&](const SavedServer& t) { return t.address == s.address; }); });
    out.insert(out.begin(), g_today->begin(), g_today->end());
    return out;
}
void LookForServers() {
    static std::optional<Clock::time_point> asked;
    if (asked && Clock::now() - *asked < std::chrono::minutes(10)) return;
    if (!AnyOfOurs(ServersInFile())) return;
    asked = Clock::now();
    const char* const test = std::getenv("WIICOMPILED_SERVER_LIST");     // for tests: another address, or "off"
    const std::string address = test && *test ? test : kServerList;
    if (address == "off") return;
    std::thread([address] {
        const std::string text = Download(address, 64 * 1024);
        std::vector<SavedServer> list = ReadToday(text);
        RT_LOG(RT_TAG_OS) << "servers: the list of today has " << list.size() << (list.empty() ? ", so the last one stays" : "") << std::endl;
        if (list.empty()) return;
        WriteJson(Folder() / "our-servers.json", Json().Set("list", text));
        std::lock_guard g(g_listLock);
        g_today = std::move(list);
        ++g_listNumber;
    }).detach();
}
int ServerListNumber() { std::lock_guard g(g_listLock); return g_listNumber; }
std::vector<SavedServer> LoadServers() {
    Json j;
    std::vector<SavedServer> out;
    if (ReadJson(Folder() / "servers.json", j))
        for (const Json& s : j["servers"].Items())
            if (!s["address"].Text().empty()) out.push_back({s["name"].Text(), s["address"].Text()});
    return out;
}
void SaveServers(const std::vector<SavedServer>& servers) {
    Json list = Json::List();
    for (const SavedServer& s : servers) list.Add(Json().Set("name", s.name).Set("address", s.address));
    WriteJson(Folder() / "servers.json", Json().Set("servers", list));
}

std::vector<Character> LoadCharacters() {
    std::vector<std::pair<fs::file_time_type, Character>> found;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(Folder() / "characters", ec)) {
        Json j;
        if (e.path().extension() != ".json" || !ReadJson(e.path(), j)) continue;
        Character c;
        c.uid = j["uid"].Text(); c.name = j["name"].Text();
        c.tribe = int(j["tribe"].Int()) & 3; c.gender = int(j["gender"].Int()) & 1;
        c.look = int(j["look"].Int()) & 3; c.trade = int(j["trade"].Int()) & 7;
        if (c.uid.size() != 32 || !SafeId(c.uid) || c.name.empty() || c.name.size() > 7) continue;
        if (!FromBase64(j["data"].Text(), c.data)) c.data.clear();
        for (const Json& m : j["mates"].Items()) {
            Character o;
            o.name = m["name"].Text(); o.slot = int(m["slot"].Int());
            o.tribe = int(m["tribe"].Int()) & 3; o.gender = int(m["gender"].Int()) & 1; o.look = int(m["look"].Int()) & 3; o.trade = int(m["trade"].Int()) & 7;
            if (!o.name.empty() && o.name.size() <= 7 && o.slot > 0 && o.slot < 8) c.mates.push_back(o);
        }
        found.emplace_back(e.last_write_time(ec), std::move(c));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Character> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}
bool SaveCharacter(const Character& c) {
    if (!SafeId(c.uid)) return false;
    Json mates = Json::List();
    for (const Character& m : c.mates) mates.Add(Json().Set("name", m.name).Set("slot", m.slot).Set("tribe", m.tribe).Set("gender", m.gender).Set("look", m.look).Set("trade", m.trade));
    return WriteJson(Folder() / "characters" / (c.uid + ".json"),
                     Json().Set("uid", c.uid).Set("name", c.name).Set("tribe", c.tribe).Set("gender", c.gender)
                           .Set("look", c.look).Set("trade", c.trade).Set("data", ToBase64(c.data)).Set("mates", mates));
}
void DeleteCharacter(const std::string& uid) {
    // Kept as a .deleted file: a mistaken press must not cost somebody a whole character.
    std::error_code ec;
    if (SafeId(uid)) fs::rename(Folder() / "characters" / (uid + ".json"), Folder() / "characters" / (uid + ".deleted"), ec);
}
std::vector<Caravan> LoadCaravans() {
    std::vector<Caravan> out;
    std::error_code ec;
    std::lock_guard f(Current().files);
    for (const auto& e : fs::directory_iterator(Folder() / "caravans", ec)) {
        Json copy;
        const std::string id = e.path().stem().string();
        if (e.path().extension() == ".json" && ReadCopy(id, copy)) out.push_back(FromCopy(copy));
    }
    std::sort(out.begin(), out.end(), [](const Caravan& a, const Caravan& b) { return a.played != b.played ? a.played > b.played : a.id < b.id; });
    return out;
}
bool DeleteCaravan(const std::string& id) {
    // Like characters: only out of sight, in case it was a mistake.
    std::error_code ec;
    if (!GoodId(id)) return false;
    fs::rename(CopyFile(id), Folder() / "caravans" / (id + ".deleted"), ec);
    return !ec;
}
fs::path CardFolder(const std::string& caravanId) {
    return SafeId(caravanId) ? Folder() / ("card-" + caravanId) : fs::path();
}

// ---------------------------------------------------------------- server status
void CheckServer(const std::string& address) {
    {
        std::lock_guard g(g_statusLock);
        Check& c = g_status[address];
        if (c.running) return;
        c.running = true;
    }
    std::thread([address] {
        ServerStatus s;
        s.state = ServerStatus::Offline;
        Line line;
        Json m;
        if (line.Dial(address)) {
            const auto t0 = Clock::now();
            if (line.Send(Json().Set("op", "status").Set("v", kServerVersion)) && line.Receive(m, 4000) > 0 && m["ok"].True()) {
                s.delayMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
                s.version = VersionOf(m);
                s.state = Compare(s.version);
                s.name = m["name"].Text(); s.players = int(m["players"].Int());
                s.max = int(m["max"].Int()); s.caravans = int(m["caravans"].Int());
            }
        }
        std::lock_guard g(g_statusLock);
        g_status[address] = {s, false};
    }).detach();
}
ServerStatus StatusOf(const std::string& address) { std::lock_guard g(g_statusLock); return g_status[address].status; }

// ---------------------------------------------------------------- requests
View Look() {
    Session& s = Current();
    std::lock_guard g(s.lock);
    View v = s.view;
    if (v.connected) v.silentMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - s.heard).count());
    return v;
}
Result Poll(const Pending& p) { Session& s = Current(); std::lock_guard g(s.lock); return p ? *p : Result{Result::Failed}; }

static void List(Session& s, Result& r) {
    Json reply;
    s.Ask(Json().Set("op", "list"), reply);
    if (!reply["ok"].True()) { r.error = reply["error"].Text(); return; }
    std::vector<Caravan> caravans;
    for (const Json& c : reply["caravans"].Items()) caravans.push_back(ReadCaravan(c));
    r.state = Result::Done;
    std::lock_guard g(s.lock);
    s.view.caravans = std::move(caravans);
    s.view.listed = true;
}

Pending Connect(const std::string& address) {
    return Start([address](Session& s, Result& r) {
        s.line.Close(); s.out = false; s.Forget(); s.address = address;
        { std::lock_guard g(s.lock); s.view = View(); }
        if (!s.line.Dial(address)) { r.error = "The server cannot be reached."; return; }
        Json status;
        s.Ask(Json().Set("op", "status").Set("v", kServerVersion), status);
        s.build = std::atoi(status["build"].Text().c_str());
        ServerStatus there;
        there.version = VersionOf(status);
        there.state = status["ok"].True() ? Compare(there.version) : ServerStatus::Online;
        if (r.error = WhyNot(there); !r.error.empty()) { s.line.Close(); return; }
        List(s, r);
        std::lock_guard g(s.lock);
        s.view.connected = r.state == Result::Done;
        s.heard = Clock::now();
    });
}
void Disconnect() {
    Current().Post([] {
        Session& s = Current();
        s.line.Close(); s.out = false; s.Forget(); s.address.clear();
        std::lock_guard g(s.lock);
        s.view = View();
    });
}
Pending RefreshCaravans() { return Start(List); }

Pending ChangeOptions(const Caravan& wanted) {
    return Start([wanted](Session& s, Result& r) {
        if (!s.line.Open()) { r.error = "There is no connection to the server right now."; return; }
        Json request, reply;
        s.Ask(WriteOptions(request.Set("op", "rules"), wanted), reply);           // the news comes to us as to everybody
        if (reply["ok"].True()) r.state = Result::Done; else r.error = reply["error"].Text();
    });
}

Pending CreateCaravan(const Caravan& wanted, const std::string& password) {
    return Start([=](Session& s, Result& r) {
        Json copy;
        copy.Set("id", RandomHex(16)).Set("name", wanted.name).Set("crest", wanted.crest).Set("salt", "").Set("key", "").Set("members", Json::List())
            .Set("stamp", "").Set("history", Json::List()).Set("data", "").Set("year", 1).Set("played", int64_t(std::time(nullptr)));
        WriteOptions(copy, wanted);
        if (!password.empty()) {
            const std::string salt = RandomHex(16);
            copy.Set("salt", salt).Set("key", PasswordKey(password, salt));
        }
        if (!Keep(copy)) { r.error = "The caravan could not be saved to this PC."; return; }
        r.mine = FromCopy(copy);
        r.state = Result::Done;
    });
}
constexpr int kPlacesBuild = 9;             // servers from here on count places
Pending HoldPlace(const Caravan& caravan, const std::string& password) {
    return Start([=](Session& s, Result& r) {
        if (s.build < kPlacesBuild) { r.state = s.line.Open() ? Result::Done : Result::Failed; r.error = "The connection to the server was lost."; return; }
        s.door = caravan.door;
        std::string key;
        for (const Caravan& own : LoadCaravans()) if (own.door == caravan.door) {
            std::lock_guard f(s.files);
            Json copy;
            if (ReadCopy(own.id, copy)) key = copy["key"].Text();
        }
        Json request, reply;
        request.Set("op", "hold").Set("id", caravan.door);
        // Nobody has the caravan open: then there is nothing to prove yet.
        if (Result no; !s.Prove(request, key, password, no) && !s.line.Open()) { r.error = no.error; return; }
        s.Ask(request, reply);
        if (!reply["ok"].True()) r.error = reply["error"].Text();
        else r.state = reply["password"].True() ? Result::NeedPassword : Result::Done;
    });
}
void FreePlace() {
    Current().Post([] { Session& s = Current(); Json reply; if (s.build >= kPlacesBuild && s.line.Open()) s.Ask(Json().Set("op", "hold").Set("id", ""), reply); });
}
Pending AskPlaces(int players) {
    return Start([players](Session& s, Result& r) {
        if (!s.line.Open()) { r.error = "There is no connection to the server right now."; return; }
        if (s.build < kPlacesBuild) {
            const View v = Look();
            int here = 0, all = players;
            { std::lock_guard g(s.lock); here = s.here; }
            for (const Member& m : v.members) if (m.online) all += m.players;
            if (all - here > v.caravan.limit) r.error = "This caravan is full: it is for " + std::to_string(v.caravan.limit) + " players."; else r.state = Result::Done;
            return;
        }
        Json reply;
        s.Ask(Json().Set("op", "places").Set("n", players), reply);
        if (reply["ok"].True()) r.state = Result::Done; else r.error = reply["error"].Text();
    });
}
Pending JoinCaravan(const Caravan& caravan, const Character& who, const std::string& password) {
    return Start([=](Session& s, Result& r) {
        s.Forget();
        s.door = caravan.door;
        std::string id = caravan.id;              // a member may also come in through the list of open caravans
        if (id.empty()) for (const Caravan& own : LoadCaravans()) if (own.door == caravan.door) id = own.id;
        {
            std::lock_guard f(s.files);
            if (!id.empty() && !ReadCopy(id, s.held)) { s.held = Json(); if (!caravan.id.empty()) { r.error = "The caravan on this PC is damaged."; return; } }
            else s.caravanId = id;
        }
        if (!s.Join(who, password, r)) return;
        // The host's progress counts. Keep puts this PC's own away when they set out.
        r.putAway = !s.held["id"].Text().empty() && !Follows(s.theirs, s.held);
        r.mine = FromCopy(s.held); r.theirs = FromCopy(s.theirs);
        s.Hold(s.theirs);
        r.state = Result::Done;
    });
}
Pending SetOut() {
    return Start([](Session& s, Result& r) {
        Json reply;
        s.Ask(Json().Set("op", "setout"), reply);
        if (!reply["ok"].True()) { r.error = reply["error"].Text(); return; }
        const Json& copy = reply["copy"];
        if (copy["id"].Text() != s.caravanId || !GoodCopy(copy) || !FromBase64(copy["data"].Text(), r.data)) { r.error = "The caravan's progress is damaged."; return; }
        s.Hold(copy);
        if (!s.KeepHeld()) { r.error = "The caravan could not be saved to this PC."; return; }
        s.out = true;
        r.mine = FromCopy(s.held);
        r.state = Result::Done;
    });
}
static void Show(const std::string& area, int64_t time, const std::vector<Actor>& actors, int players, int level, const Json& cart) {
    Json people = Json::List();
    for (const Actor& a : actors) people.Add(WriteActor(a));
    Session& s = Current();
    std::lock_guard g(s.lock);
    s.here = players;
    if (!s.view.connected) return;
    s.myself = Json().Set("op", "at").Set("a", area).Set("t", kGameRate == 30 ? time + kThirty : time).Set("p", people).Set("n", players).Set("s", level);
    if (!cart.IsNull()) s.myself.Set("m", cart);
    s.myselfNew = true;
    if (s.scene.area != area && !s.scene.others.empty()) { s.scene.others.clear(); ++s.scene.serial; }
    s.wake.notify_all();
}
void ShowMyself(const std::string& area, int64_t time, const std::vector<Actor>& actors, int players, int level) { Show(area, time, actors, players, level, Json()); }
void ShowCart(const std::string& area, int64_t time, int players, int level, const Cart& c) {
    Json v = Json::List();
    for (const float f : {c.x * 10, c.y * 10, c.z * 10, c.turn * 100}) v.Add(int64_t(std::lround(f)));
    v.Add(int(c.ship)); v.Add(c.stop);
    Show(area, time, {}, players, level, v);
}
Journeys OnTheirWay() { Session& s = Current(); std::lock_guard g(s.lock); return s.journeys; }
void CampPlayers(std::vector<Character> mates, int ready) {
    Json list = Json::List();
    for (const Character& c : mates) list.Add(Json().Set("name", c.name).Set("tribe", c.tribe).Set("gender", c.gender).Set("look", c.look));
    { Session& s = Current(); std::lock_guard g(s.lock); s.mates = std::move(list); s.ready = ready; s.matesNew = true; }
    ShowMyself("", 0, {}, int(mates.size()) + 1, 0);      // travelling with nobody in sight: only who is here counts
}
void Choosing(int player) {
    Session& s = Current();
    std::lock_guard g(s.lock);
    if (s.ready == player) return;
    s.ready = player; s.matesNew = true;                  // goes with the next "at"
}
void Tell(const Json& what) {
    Session& s = Current();
    std::lock_guard g(s.lock);
    if (!s.view.connected || s.tells.size() > 200) return;
    s.tells.push_back(what);
    s.wake.notify_all();
}
std::vector<Told> TakeTold() { Session& s = Current(); std::lock_guard g(s.lock); return std::exchange(s.told, {}); }
std::string MyMember() { Session& s = Current(); std::lock_guard g(s.lock); return s.view.me; }
Scene Around() { Session& s = Current(); std::lock_guard g(s.lock); return s.scene; }

void LeaveCaravan() {
    Current().Post([] {
        Session& s = Current();
        Json reply;
        if (!s.caravanId.empty()) s.Ask(Json().Set("op", "leave"), reply);
        s.out = false; s.Forget();
        std::lock_guard g(s.lock);
        s.view.joined = s.view.away = false; s.view.members.clear();
    });
}
bool StoreProgress(const std::vector<uint8_t>& data, int year) {
    Session& s = Current();
    bool connected;
    { std::lock_guard g(s.lock); connected = s.view.connected; }
    bool written = false, any = false;
    {
        // Here and now: once the player has been told, the window may be closed.
        std::lock_guard f(s.files);
        if (any = !s.caravanId.empty(); any) {
            const Json last = s.pending.IsObject() ? s.pending : s.held;            // several saves without a connection
            Json next = s.held, history = Json::List();
            const std::vector<Json>& before = last["history"].Items();
            for (size_t i = before.size() >= kMaxHistory ? before.size() - kMaxHistory + 1 : 0; i < before.size(); ++i) history.Add(before[i]);
            history.Add(last["stamp"]);
            next.Set("stamp", RandomHex(8)).Set("history", history).Set("year", year).Set("played", int64_t(std::time(nullptr))).Set("data", ToBase64(data));
            written = WriteJson(UnsentFile(s.caravanId), next);
            s.pending = next;                                                       // sent all the same if the disk is full
            s.pendingAway |= !connected;
        }
    }
    {
        std::lock_guard g(s.lock);
        if (written) s.view.unsent = 1;
        else s.view.trouble = "The caravan's progress could not be saved to this PC!";
    }
    if (any) s.Post([] { Current().SendUnsent(); });      // offline: Idle() connects again and sends it
    return written;
}

} // namespace FfccOnline
