// The caravan as one: across the world map the host's PC drives and the others ride along; where a scene takes
// somebody, their friends come too; and the host's story is everybody's story.
#pragma once
#include "online_client.h"

#include <optional>

struct CpuContext;

namespace FfccOnline {

void MapFrame(CpuContext* ctx, const Scene& around, const std::string& area, bool world);     // every frame, in every scene
void MapHear(CpuContext* ctx, const Told& told);
void MapAsked();                                          // the hooks load the next scene, not the game's script
std::string MapLeaving(std::string next);                 // this PC loads another scene; where it really goes
void MapTest(int node);                                   // for tests: to this place on the map
void MapAway(const std::string& scene);                                          // nowhere others can see
bool MapPads(uint16_t& buttons);                          // riding along: what the game gets instead of the controller
bool MapStray();                                          // the friends have moved on while this PC was loading
bool MapGoing();                                          // the others have left this scene, and we are to follow
float MapFade();
std::optional<Cart> MapCart();                            // where our caravan stands on the world map
void MapDraw(CpuContext* ctx);                            // who drives, and the host's crown
bool IsHost(const std::string& id);                       // wears the crown; only while friends are here
bool TakeTravel(std::string& scene);                      // hooks: the scene to go to now, if any

} // namespace FfccOnline
