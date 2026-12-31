// The game's side of the caravan server (server/caravan_server.py) and the player's own files.
// Everything here is host code: no guest memory, safe to call from the game thread every frame.
#pragma once
#include "online_json.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FfccOnline {

constexpr int kDefaultPort = 27440;
constexpr const char* kVersion = "0.4.1";          // of this game: the release and its tag. Goes up with every release
constexpr const char* kServerVersion = "0.4.0";    // of the servers it plays on (VERSION in caravan_server.py), which let in nobody else. Goes up only when games or
                                                   // servers from before could no longer play with these; see "Versions" in server/README.md

// ---- the player's files, kept in UserData/online
struct SavedServer { std::string name, address; bool bundled = false; };
struct Character {
    std::string uid, name;
    int tribe = 0, gender = 0, look = 0, trade = 0;
    std::vector<uint8_t> data;      // the game's own character record; empty until the first save
    int slot = 0;                   // the place in that record, for the others in it
    std::vector<Character> mates;   // made in camp for other players on this PC, not in the record yet
};
std::vector<SavedServer> BundledServers();  // servers.txt next to the program, never written by the game; our own servers in it as they are today
void LookForServers();                      // at the title: asks which servers we have today
int ServerListNumber();                     // goes up when that has changed the list
std::vector<SavedServer> LoadServers();     // the player's own list
void SaveServers(const std::vector<SavedServer>& servers);
std::vector<Character> LoadCharacters();    // the last used one first
bool SaveCharacter(const Character& c);
void DeleteCharacter(const std::string& uid);
std::filesystem::path CardFolder(const std::string& caravanId);      // a path: folders may have names in any script

// ---- is a server there?
struct ServerStatus {
    enum State { Checking, Online, Offline, OutdatedClient, OutdatedServer } state = Checking;      // the last two: nobody with this game may join there
    std::string name, version;      // version: empty for servers from before 0.3.0
    int players = 0, max = 0, caravans = 0, delayMs = 0;
};
void CheckServer(const std::string& address);              // starts a check in the background
ServerStatus StatusOf(const std::string& address);
std::string WhyNot(const ServerStatus& s);                 // why this game may not join there; empty: it may

// ---- the connection
constexpr int kWidestCircle = 150;    // the chalice's circle, in percent of the original (up to 0.4.0: 200; a caravan from then gets this)
struct Caravan {
    std::string id;                 // known to its members only; empty for others' caravans
    std::string door;               // what the server calls it
    std::string name, out;          // out: who is travelling with it
    std::string head;               // the host, who sets out first and whose progress counts; empty: an older server does not say
    std::string where;              // the scene the travellers are in; empty: on the world map
    bool opening = false;           // they watch the story's opening
    bool onMap = false;             // some of them are on the world map; an older server does not say
    int crest = 0, online = 0, members = 0, year = 1, party = 0;     // party: how many are out
    int prizes = 0;                 // kOneEach, kShared
    int players = -1, limit = 4;    // how many places are taken, whoever still chooses a character included (-1: an older server does not say), of how many
    int choosing = 0;               // of those: not in the camp yet
    int loot = 0;                   // in the levels. 0: whoever is first, 1: everybody gets their own (as prizes: kShared is something else)
    bool moogle = true;             // he comes along where one plays alone on a PC
    int circle = 100, pace = 100;   // the chalice's circle, in percent of the original; the moogle's speed: 100 is standard, more is fast
    int64_t played = 0;
    bool locked = false;
    bool unsaved = false;           // this PC's copy has no progress in it yet
};
// The choice at the end of a level. OneEach, as in the original: every prize goes to one player only, and the caravan
// chooses one after the other. Shared: everybody has the same prizes to choose from.
enum Prizes : int { kOneEach = 0, kShared = 1 };
// Every member's PC keeps a copy of the caravan, its progress included, in UserData/online/caravans.
std::vector<Caravan> LoadCaravans();        // the ones on this PC, the last played first
bool DeleteCaravan(const std::string& id);
struct Member { std::string name; int tribe = 0, gender = 0, look = 0, trade = 0; bool online = false, out = false; int players = 1; std::vector<Member> mates; int ready = 0; bool head = false; std::string id; };      // players: on that member's PC; mates: the others there; ready: 1 to 3, a player there is choosing a character

struct View {
    bool connected = false, listed = false, joined = false;
    std::vector<Caravan> caravans;
    Caravan caravan;                // the joined one
    std::vector<Member> members;
    std::string me;                 // which of them this PC is (Member::id); empty with older servers
    std::map<std::string, int> levels;      // where friends are, and for how many that level was filled with monsters
    int unsent = 0;                 // progress waiting for the connection
    int stored = 0;                 // how often the server has taken progress in
    int heard = 0;                  // how often a friend's has come in
    std::string trouble;            // why progress was refused
    std::string leader;             // somebody else keeps the world's progress; empty: this player does
    int silentMs = 0;               // connected, but nothing has come from the server for this long
    bool away = false;              // out with the caravan, and trying to get back to the server
};
View Look();

// One request at a time; the menu polls the result.
struct Result {
    enum State { Waiting, Done, Failed, NeedPassword } state = Waiting;
    std::string error;
    Caravan mine, theirs;           // JoinCaravan: this PC's copy and the host's; CreateCaravan, SetOut: mine is the caravan
    bool putAway = false;           // JoinCaravan: this PC's copy has progress that the host's does not have
    std::vector<uint8_t> data;      // SetOut: the caravan's progress, empty for a new caravan
};
using Pending = std::shared_ptr<Result>;
Result Poll(const Pending& p);

Pending Connect(const std::string& address);
void Disconnect();
Pending RefreshCaravans();
Pending CreateCaravan(const Caravan& wanted, const std::string& password);          // name, crest and options
Pending ChangeOptions(const Caravan& wanted);                               // of the joined caravan; only its host may
Pending HoldPlace(const Caravan& caravan, const std::string& password);     // while a character is chosen for it; refused when it is full
void FreePlace();
Pending AskPlaces(int players);             // before one more on this PC: so many, whoever is choosing a character included
Pending JoinCaravan(const Caravan& caravan, const Character& who, const std::string& password);
Pending SetOut();
void CampPlayers(std::vector<Character> mates, int ready = 0);      // who else plays on this PC, and who is still choosing
void Choosing(int player);                  // on the way: 1 to 3, that player is choosing a character; 0: nobody
void LeaveCaravan();
// Progress is on this PC's disk when this returns (false: it could not be written), and sent as soon as the connection allows.
bool StoreProgress(const std::vector<uint8_t>& data, int year);

// ---- who else is in this scene
struct Actor {                      // one character, as its own PC shows it right now
    int slot = 0, model = 0, variant = 0;
    float x = 0, y = 0, z = 0, turn = 0, scale = 1;
    std::string motion;             // the animation's name; its owner's model number and flags
    int motionOf = 0, motionFlags = 1;
    float frame = 0;
    int worn = 0;                   // the model it shows instead, for PCs that have it (online_looks.h)
    int weapon = 0, weaponVariant = 0, shield = 0;
    uint32_t parts = 0xFFFFFFFFu;   // visible mesh parts
    int hp = 0, maxHp = 0;
    bool menu = false;              // looks through its things: the game waits while everybody does
    std::string name;
};
struct Traveller { std::string id, caravan; int64_t time = 0; int rate = 25; std::vector<Actor> actors; bool fell = false; };     // fell: nobody of theirs was on their feet when they last had bodies
struct Scene {
    std::string area, me, host, caravan;    // host: whose PC decides here for this caravan
    std::string hostName;
    int friends = 0;                        // of this caravan in this scene, this player included
    uint64_t serial = 0;                    // grows with every update from the server
    std::vector<Traveller> others;
};
void ShowMyself(const std::string& area, int64_t time, const std::vector<Actor>& actors, int players, int level);   // players: on this PC; level: see online_scale.h; empty area: nowhere
std::string MyMember();             // View::me
Scene Around();
// ---- the other caravans, for whoever is on the world map
struct Cart { float x = 0, y = 0, z = 0, turn = 0; bool ship = false; int stop = -1; };     // stop: the place it stands at, -1: on its way
struct Journeying { std::string door, name, scene; bool seen = false; Cart cart; };          // scene: empty on the map; seen: the server knows a cart
struct Journeys { std::vector<Journeying> others; std::map<std::string, int> players; };     // players: in every place ("river" for river_0 and river_1), friends included
void ShowCart(const std::string& area, int64_t time, int players, int level, const Cart& cart);      // ShowMyself on the world map
Journeys OnTheirWay();
// Things that happen, for the members of this caravan in the same scene.
class Json;
void Tell(const Json& what);
struct Told { std::string from; std::shared_ptr<const Json> what; bool host = false; };        // host: they were it when they said so
std::vector<Told> TakeTold();

} // namespace FfccOnline
