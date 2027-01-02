// The caravan's music. The world map's script starts a place's music and loads its sounds before it goes there, and the
// place's own script only carries on with them. Whoever is taken along, or comes later, has to do the same.
#pragma once
#include "online_json.h"

struct CpuContext;

namespace FfccOnline {

Json SoundState();                                      // what plays here and which sounds were made ready for the next scene
void SoundTake(const Json& state);                      // the next scene is entered with this
void SoundFade(CpuContext* ctx, const Json& state);     // on the way there: the old music ends
void SoundLeaving(CpuContext* ctx);                     // the scene is about to be thrown away
void SoundJoin(CpuContext* ctx, const Json& state);     // what plays where we have just arrived
int SoundAhead();                                       // walking out: the instruments for what comes next once the music fades, -1 before
void SoundExit(CpuContext* ctx, int wave);              // the same for whoever walks out with a friend

} // namespace FfccOnline
