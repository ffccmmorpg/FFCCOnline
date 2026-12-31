// The other caravans on the world map: see-through carts on the roads, and beside a town or level while their players are in it.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void GhostsFrame(CpuContext* ctx, uint32_t cart, bool map);      // every game frame on the world map; cart: ours, 0: not there yet
void GhostsDraw(CpuContext* ctx);                                 // over the finished picture: the other caravans' names
void GhostsPlace(CpuContext* ctx);                                // in the preview of a place, right after the game has drawn it: how many play there
void GhostsGone(CpuContext* ctx);                                 // the map is about to be thrown away

} // namespace FfccOnline
