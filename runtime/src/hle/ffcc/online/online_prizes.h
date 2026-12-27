// The choice at the end of a level, for a whole caravan on several PCs.
//
// While a level lasts every PC tells its players' scores and the artifacts they found. The host draws the prizes from
// that and settles who chooses when. Then every PC runs the game's own choice with that list: with one prize each, a PC
// lets its players choose when it is their turn and marks what the others took.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

class Painter;

void PrizesHear(const Told& told, const Scene& around);
void PrizesFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void PrizesGone();                                       // the scene is thrown away
void PrizesDraw(Painter& p);
bool PrizesOpen();
void PrizesPlaces(bool common);                          // around the game's drawing: each player's place in the whole caravan

} // namespace FfccOnline
