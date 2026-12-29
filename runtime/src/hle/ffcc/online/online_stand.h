// Friends as the game's own players.
//
// Every friend has a character object here, outside the game's lists: nothing on this PC moves it, no controller reaches
// it. It is what the friend's PC says it is. The game's code meets it wherever it would meet a player on this PC: enemies
// aim at it, spells have it as their caster, effects hang on it, and it has a corner of the screen.
//
// What a player's character puts into the world on its own PC (effects and sounds) is told and happens here too, from
// the friend's character. Whom it hurts or heals is decided where the victim is: monsters on the friend's PC, our
// players here.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

struct FriendBody { std::string key; Actor now; double clock = 0; uint32_t body = 0, weapon = 0, shield = 0; };       // key: id/slot; clock: the moment that is shown
struct FriendAim { int state = 0, item = 0, charged = 0, released = 0; float x = 0, y = 0, z = 0; };

void StandsHear(CpuContext* ctx, const Told& told);
void StandsFrame(CpuContext* ctx, const Scene& around, const std::string& area, int64_t time, const std::vector<FriendBody>& friends);      // after they have been posed
void StandUndressed(CpuContext* ctx, const std::string& key);                   // its model is about to go
void StandsGone(CpuContext* ctx);
void StandAim(const std::string& key, const FriendAim* aim);                    // null: aims at nothing
uint32_t Stand(const std::string& key);                                         // the object; 0: no such friend here
uint32_t StandAt(int seat);                                                     // by its place among the four players
void PaintCorner(CpuContext* ctx);                                               // before a menu rectangle: a corner's frame in its player's colour
int CornerOf(const std::string& id);                                            // 0..3, -1: none
bool StandsMoogle(uint32_t object);                                             // our moogle, and a friend's PC leads him (online_share.cpp)

// While it exists the four players are ours and our friends, as if all of them sat at this PC.
class Everybody {
public:
    Everybody();
    ~Everybody();
    Everybody(const Everybody&) = delete;
    Everybody& operator=(const Everybody&) = delete;
private:
    bool m_on;
    uint32_t m_objects[4], m_works[4];
    uint8_t m_onePlayer;
};
// While it exists, this corner of the screen (0..3) shows its friend, if it has one.
class StandCorner {
public:
    explicit StandCorner(uint32_t seat);
    ~StandCorner();
    StandCorner(const StandCorner&) = delete;
    StandCorner& operator=(const StandCorner&) = delete;
private:
    uint32_t m_seat, m_object = 0, m_work = 0;
    uint8_t m_onePlayer = 0;
    bool m_on;
};
// While it exists nothing is told: every PC does this by itself.
struct Quiet { Quiet(); ~Quiet(); };
// While it exists, effects on friends are left to their own PCs, which tell of them.
struct OnlyOurs { OnlyOurs(); ~OnlyOurs(); };

} // namespace FfccOnline
