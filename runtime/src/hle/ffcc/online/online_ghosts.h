// The other caravans on the world map: see-through carts on the roads, and beside a town or level while their players are in it.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void GhostsFrame(CpuContext* ctx, uint32_t cart, bool map);      // every game frame on the world map; cart: ours, 0: not there yet
void GhostsDraw(CpuContext* ctx);                                 // over the finished picture: names, and how many play where we stand
void GhostsGone(CpuContext* ctx);                                 // the map is about to be thrown away

} // namespace FfccOnline
