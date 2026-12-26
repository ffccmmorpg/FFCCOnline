// The game's side of the caravan server (server/caravan_server.py) and the player's own files.
// Everything here is host code: no guest memory, safe to call from the game thread every frame.
#pragma once
#include "online_json.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace FfccOnline {

constexpr int kDefaultPort = 27440;

// ---- the player's files, kept in UserData/online
struct SavedServer { std::string name, address; };
struct Character {
    std::string uid, name;
    int tribe = 0, gender = 0, look = 0, trade = 0;
    std::vector<uint8_t> data;      // the game's own character record; empty until the first save
};
std::vector<SavedServer> LoadServers();
void SaveServers(const std::vector<SavedServer>& servers);
std::vector<Character> LoadCharacters();    // the last used one first
bool SaveCharacter(const Character& c);
void DeleteCharacter(const std::string& uid);
std::string CardFolder(const std::string& caravanId);

// ---- is a server there?
struct ServerStatus {
    enum State { Checking, Online, Offline, Different } state = Checking;
    std::string name;
    int players = 0, max = 0, caravans = 0, delayMs = 0;
};
void CheckServer(const std::string& address);              // starts a check in the background
ServerStatus StatusOf(const std::string& address);

// ---- the connection
struct Caravan {
    std::string id, name, out;      // out: who is travelling with it
    int crest = 0, online = 0, members = 0, year = 1;
    int64_t played = 0;
    bool locked = false;
};
struct Member { std::string name; int tribe = 0, gender = 0, look = 0, trade = 0; bool online = false, out = false; };

struct View {
    bool connected = false, listed = false, joined = false;
    std::vector<Caravan> caravans;
    Caravan caravan;                // the joined one
    std::vector<Member> members;
    int unsent = 0;                 // progress waiting for the connection
    int stored = 0;                 // how often the server has taken progress in
    std::string trouble;            // why progress was refused
};
View Look();

// One request at a time; the menu polls the result.
struct Result {
    enum State { Waiting, Done, Failed, NeedPassword } state = Waiting;
    std::string error, id;
    std::vector<uint8_t> data;      // SetOut: the caravan's progress, empty for a new caravan
};
using Pending = std::shared_ptr<Result>;
Result Poll(const Pending& p);

Pending Connect(const std::string& address);
void Disconnect();
Pending RefreshCaravans();
Pending CreateCaravan(const std::string& name, int crest, const std::string& password);
Pending JoinCaravan(const std::string& id, const Character& who, const std::string& password);
Pending SetOut();
void LeaveCaravan();
// Progress is written to disk first and sent as soon as the connection allows.
void StoreProgress(const std::vector<uint8_t>& data, int year);

} // namespace FfccOnline
