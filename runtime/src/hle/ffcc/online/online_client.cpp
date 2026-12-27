#include "online_client.h"

#include "runtime_log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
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
namespace {

// ---- files
fs::path Folder() {
    const fs::path p = RuntimeConfigFile::ApplicationDataDirectory() / "online";
    std::error_code ec;
    fs::create_directories(p / "characters", ec);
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
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(static_cast<const char*>(data), std::streamsize(size));
        f.flush();
        if (!f) return false;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    return !ec;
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
                Close();
                return -1;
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

Caravan ReadCaravan(const Json& j) {
    Caravan c;
    c.id = j["id"].Text(); c.name = j["name"].Text(); c.out = j["out"].Text(); c.where = j["where"].Text();
    if (c.where.size() > 15 || c.where.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) c.where.clear();
    c.crest = int(j["crest"].Int()) & 3; c.online = int(j["online"].Int()); c.members = int(j["members"].Int());
    c.party = int(j["party"].Int()); c.year = int(j["year"].Int(1)); c.played = j["played"].Int(); c.locked = j["locked"].True();
    return c;
}
std::vector<Member> ReadMembers(const Json& j) {
    std::vector<Member> out;
    for (const Json& m : j.Items())
        out.push_back({m["name"].Text(), int(m["tribe"].Int()) & 3, int(m["gender"].Int()) & 1, int(m["look"].Int()) & 3,
                       int(m["trade"].Int()) & 7, m["online"].True(), m["out"].True()});
    return out;
}

// ---- characters in a scene. Other players are strangers: nothing they send is taken at face value.
Json WriteActor(const Actor& a) {
    Json j = Json::List();
    for (const float v : {float(a.slot), float(a.model), float(a.variant), a.x * 100, a.y * 100, a.z * 100, a.turn * 1000, a.scale * 1000})
        j.Add(int64_t(std::llround(v)));
    j.Add(a.motion);
    for (const float v : {float(a.motionOf), float(a.motionFlags), a.frame * 100, float(a.weapon), float(a.weaponVariant), float(a.shield)})
        j.Add(int64_t(std::llround(v)));
    j.Add(int64_t(a.parts)); j.Add(a.hp); j.Add(a.maxHp); j.Add(a.name); j.Add(int(a.menu));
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

    // Only the session thread touches these.
    Line line;
    std::string address, caravanId;
    Character who;
    bool out = false;                 // this player is travelling with the caravan
    int rev = 0;
    Json myself;                      // under the lock: the next "at"
    bool myselfNew = false;
    Scene scene;                      // under the lock
    std::deque<Json> tells;           // under the lock
    std::vector<Told> told;           // under the lock
    Clock::time_point lastPing{}, retryAt{};

    ~Session() { { std::lock_guard g(lock); stop = true; } wake.notify_all(); if (thread.joinable()) thread.join(); }

    void Post(std::function<void()> job) {
        std::lock_guard g(lock);
        if (!thread.joinable()) thread = std::thread([this] { Run(); });
        jobs.push_back(std::move(job));
        wake.notify_all();
    }

    void Notice(const Json& m) {
        std::lock_guard g(lock);
        if (m["ev"].Text() == "members") { view.members = ReadMembers(m["members"]); view.caravan = ReadCaravan(m["caravan"]); }
        if (m["ev"].Text() == "seen") {
            scene.area = m["a"].Text(); scene.me = m["me"].Text(); scene.host = m["host"].Text(); scene.caravan = caravanId;
            scene.hostName = m["hn"].Text(); scene.friends = int(m["n"].Int(1));
            scene.others.clear();
            for (const Json& o : m["p"].Items()) {
                Traveller t;
                t.id = o["id"].Text(); t.caravan = o["c"].Text(); t.time = o["t"].Int();
                for (const Json& p : o["p"].Items()) { Actor a; if (t.actors.size() < 4 && ReadActor(p, a)) t.actors.push_back(std::move(a)); }
                if (!t.id.empty() && t.id.size() <= 16 && scene.others.size() < 64) scene.others.push_back(std::move(t));
            }
            ++scene.serial;
        }
        if (m["ev"].Text() == "told" && told.size() < 1000) told.push_back({m["from"].Text(), std::make_shared<const Json>(m["m"])});
        if (m["ev"].Text() == "bye") { view.joined = false; view.trouble = m["why"].Text(); caravanId.clear(); }
    }

    // Send a request and wait for its answer; notices that arrive in between are handled on the way.
    bool Ask(const Json& request, Json& reply) {
        if (line.Open() && line.Send(request)) {
            lastPing = Clock::now();
            const auto until = lastPing + std::chrono::seconds(10);
            while (Clock::now() < until) {
                const int got = line.Receive(reply, 250);
                if (got < 0) break;
                if (got == 0) continue;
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

    void Lost() { std::lock_guard g(lock); view.connected = false; tells.clear(); told.clear(); scene.others.clear(); ++scene.serial; }

    static fs::path TokenFile() { return Folder() / "caravans.json"; }
    static std::string TokenKey(const std::string& cid, const std::string& uid) { return cid + "-" + uid; }
    static fs::path UnsentFile(const std::string& cid) { return Folder() / ("unsent-" + cid + ".json"); }

    bool Join(const std::string& id, const Character& c, const std::string& password, Result& r) {
        Json tokens, reply;
        ReadJson(TokenFile(), tokens);
        Json member;
        member.Set("uid", c.uid).Set("name", c.name).Set("tribe", c.tribe).Set("gender", c.gender).Set("look", c.look).Set("trade", c.trade);
        Json request;
        request.Set("op", "join").Set("id", id).Set("member", member);
        const std::string token = tokens[TokenKey(id, c.uid).c_str()].Text();
        if (!token.empty()) request.Set("token", token);
        if (!password.empty()) {
            Json challenge;
            Ask(Json().Set("op", "challenge").Set("id", id), challenge);
            if (!challenge["ok"].True()) { r.error = challenge["error"].Text(); return false; }
            if (!challenge["salt"].Text().empty())
                request.Set("proof", PasswordProof(PasswordKey(password, challenge["salt"].Text()), challenge["nonce"].Text()));
        }
        Ask(request, reply);
        if (!reply["ok"].True()) { r.error = reply["error"].Text(); return false; }
        if (!reply["joined"].True()) { r.state = Result::NeedPassword; return false; }
        tokens.Set(TokenKey(id, c.uid).c_str(), reply["token"]);
        WriteJson(TokenFile(), tokens);
        caravanId = id; who = c;
        std::lock_guard g(lock);
        view.joined = true;
        view.trouble.clear();
        view.caravan = ReadCaravan(reply["caravan"]);
        view.members = ReadMembers(reply["members"]);
        return true;
    }

    // Send stored progress. Returns false when it must be tried again later.
    bool SendUnsent() {
        Json stored;
        if (caravanId.empty() || !ReadJson(UnsentFile(caravanId), stored)) return true;
        Json reply;
        if (!Ask(Json().Set("op", "save").Set("rev", stored["rev"]).Set("year", stored["year"]).Set("data", stored["data"]), reply)) return false;
        std::error_code ec;
        std::lock_guard g(lock);
        view.unsent = 0;
        if (reply["ok"].True() && !reply["kept"].True()) {
            // Somebody else leads: the world is theirs to store. This player's characters are saved here already.
            view.leader = reply["leader"].Text();
            fs::remove(UnsentFile(caravanId), ec);
        } else if (reply["ok"].True()) {
            view.leader.clear();
            rev = int(reply["rev"].Int());
            ++view.stored;
            fs::remove(UnsentFile(caravanId), ec);
            RT_LOG(RT_TAG_OS) << "online: caravan progress stored, revision " << rev << std::endl;
        } else {
            // Somebody else's progress is newer. Keep ours on disk under another name instead of dropping it.
            view.trouble = reply["error"].Text();
            fs::rename(UnsentFile(caravanId), Folder() / ("refused-" + caravanId + ".json"), ec);
            RT_LOG(RT_TAG_OS) << "online: progress refused: " << view.trouble << std::endl;
        }
        return true;
    }

    void Idle() {
        Json m;
        if (line.Open()) {
            int got = 0;
            while ((got = line.Receive(m, 0)) > 0) Notice(m);
            Json at;
            std::deque<Json> send;
            { std::lock_guard g(lock); if (std::exchange(myselfNew, false)) at = myself; send.swap(tells); }
            for (const Json& t : send) if (got >= 0 && !line.Send(Json().Set("op", "tell").Set("m", t))) got = -1;     // first: they belong to where we still are
            if (got >= 0 && at.IsObject() && !line.Send(at)) got = -1;
            if (got < 0) Lost();
            else if (Clock::now() - lastPing > std::chrono::seconds(8)) Ask(Json().Set("op", "ping"), m);
        } else if (out && !address.empty() && Clock::now() > retryAt) {
            // Dropped in the middle of a journey: get back in quietly, then send what is waiting.
            retryAt = Clock::now() + std::chrono::seconds(10);
            Result r;
            if (line.Dial(address) && Join(caravanId, who, "", r) && SendUnsent()) {
                { std::lock_guard g(lock); view.connected = true; }
                Ask(Json().Set("op", "setout"), m);
                if (m["ok"].True()) rev = int(m["rev"].Int());
                RT_LOG(RT_TAG_OS) << "online: connected again" << std::endl;
            }
        }
    }

    void Run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock g(lock);
                wake.wait_for(g, std::chrono::milliseconds(out ? 10 : 100), [this] { return stop || myselfNew || !tells.empty() || !jobs.empty(); });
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
std::vector<SavedServer> BundledServers() {
    std::vector<SavedServer> out;
    const char* home = std::getenv("WIICOMPILED_HOME");              // tests bring their own
    const auto program = home && *home ? std::optional<fs::path>(home) : RuntimeConfigFile::ExecutableDirectory();
    if (!program) return out;
    std::ifstream f(*program / "servers.txt");
    const auto trim = [](const std::string& s) {
        const size_t a = s.find_first_not_of(" \t\r\xEF\xBB\xBF");
        return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
    };
    for (std::string line; std::getline(f, line) && out.size() < 50;) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        const std::string address = trim(eq == std::string::npos ? line : line.substr(eq + 1));
        if (!address.empty()) out.push_back({eq == std::string::npos ? "" : trim(line.substr(0, eq)), address, true});
    }
    return out;
}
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
        found.emplace_back(e.last_write_time(ec), std::move(c));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Character> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}
bool SaveCharacter(const Character& c) {
    if (!SafeId(c.uid)) return false;
    return WriteJson(Folder() / "characters" / (c.uid + ".json"),
                     Json().Set("uid", c.uid).Set("name", c.name).Set("tribe", c.tribe).Set("gender", c.gender)
                           .Set("look", c.look).Set("trade", c.trade).Set("data", ToBase64(c.data)));
}
void DeleteCharacter(const std::string& uid) {
    // Kept as a .deleted file: a mistaken press must not cost somebody a whole character.
    std::error_code ec;
    if (SafeId(uid)) fs::rename(Folder() / "characters" / (uid + ".json"), Folder() / "characters" / (uid + ".deleted"), ec);
}
std::string CardFolder(const std::string& caravanId) {
    return SafeId(caravanId) ? (Folder() / ("card-" + caravanId)).string() : std::string();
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
            if (line.Send(Json().Set("op", "status")) && line.Receive(m, 4000) > 0 && m["ok"].True()) {
                s.delayMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
                s.state = m["proto"].Int() == 1 ? ServerStatus::Online : ServerStatus::Different;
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
View Look() { Session& s = Current(); std::lock_guard g(s.lock); return s.view; }
Result Poll(const Pending& p) { Session& s = Current(); std::lock_guard g(s.lock); return p ? *p : Result{Result::Failed, "", "", {}}; }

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
        s.line.Close(); s.out = false; s.caravanId.clear(); s.address = address;
        { std::lock_guard g(s.lock); s.view = View(); }
        if (!s.line.Dial(address)) { r.error = "The server cannot be reached."; return; }
        List(s, r);
        std::lock_guard g(s.lock);
        s.view.connected = r.state == Result::Done;
    });
}
void Disconnect() {
    Current().Post([] {
        Session& s = Current();
        s.line.Close(); s.out = false; s.caravanId.clear(); s.address.clear();
        std::lock_guard g(s.lock);
        s.view = View();
    });
}
Pending RefreshCaravans() { return Start(List); }

Pending CreateCaravan(const std::string& name, int crest, const std::string& password) {
    return Start([=](Session& s, Result& r) {
        Json request, reply;
        request.Set("op", "create").Set("name", name).Set("crest", crest);
        if (!password.empty()) {
            const std::string salt = RandomHex(16);
            request.Set("salt", salt).Set("key", PasswordKey(password, salt));
        }
        s.Ask(request, reply);
        if (!reply["ok"].True()) { r.error = reply["error"].Text(); return; }
        r.id = reply["id"].Text();
        r.state = Result::Done;
    });
}
Pending JoinCaravan(const std::string& id, const Character& who, const std::string& password) {
    return Start([=](Session& s, Result& r) { if (SafeId(id) && s.Join(id, who, password, r)) r.state = Result::Done; });
}
Pending SetOut() {
    return Start([](Session& s, Result& r) {
        Json reply, stored;
        s.Ask(Json().Set("op", "setout"), reply);
        if (!reply["ok"].True()) { r.error = reply["error"].Text(); return; }
        s.rev = int(reply["rev"].Int());
        const bool leads = reply["leads"].True();
        if (!FromBase64(reply["data"].Text(), r.data)) { r.error = "The caravan's progress is damaged."; return; }
        // Progress from an earlier evening that never reached the server, and nobody has played since.
        if (leads && ReadJson(Session::UnsentFile(s.caravanId), stored)) {
            std::vector<uint8_t> mine;
            if (stored["rev"].Int(-1) == s.rev && FromBase64(stored["data"].Text(), mine)) r.data = std::move(mine);
            s.SendUnsent();
        }
        s.out = true;
        r.state = Result::Done;
    });
}
void ShowMyself(const std::string& area, int64_t time, const std::vector<Actor>& actors) {
    Json people = Json::List();
    for (const Actor& a : actors) people.Add(WriteActor(a));
    Session& s = Current();
    std::lock_guard g(s.lock);
    if (!s.view.connected) return;
    s.myself = Json().Set("op", "at").Set("a", area).Set("t", time).Set("p", people);
    s.myselfNew = true;
    if (s.scene.area != area && !s.scene.others.empty()) { s.scene.others.clear(); ++s.scene.serial; }
    s.wake.notify_all();
}
void Tell(const Json& what) {
    Session& s = Current();
    std::lock_guard g(s.lock);
    if (!s.view.connected || s.tells.size() > 200) return;
    s.tells.push_back(what);
    s.wake.notify_all();
}
std::vector<Told> TakeTold() { Session& s = Current(); std::lock_guard g(s.lock); return std::exchange(s.told, {}); }
Scene Around() { Session& s = Current(); std::lock_guard g(s.lock); return s.scene; }

void LeaveCaravan() {
    Current().Post([] {
        Session& s = Current();
        Json reply;
        if (!s.caravanId.empty()) s.Ask(Json().Set("op", "leave"), reply);
        s.out = false; s.caravanId.clear();
        std::lock_guard g(s.lock);
        s.view.joined = false; s.view.members.clear();
    });
}
void StoreProgress(const std::vector<uint8_t>& data, int year) {
    { Session& s = Current(); std::lock_guard g(s.lock); s.view.unsent = 1; }
    Current().Post([data, year] {
        Session& s = Current();
        if (s.caravanId.empty()) return;
        WriteJson(Session::UnsentFile(s.caravanId), Json().Set("rev", s.rev).Set("year", year).Set("data", ToBase64(data)));
        s.SendUnsent();      // offline: Idle() connects again and sends it
    });
}

} // namespace FfccOnline
