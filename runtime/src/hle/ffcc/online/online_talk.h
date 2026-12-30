// Story scenes together: one player reads on and chooses, the others see the same; and nobody starts playing before
// everybody has come out of the scene. A talk with somebody stays on the PC of whoever talks; the others get what it
// has changed in the caravan's story.
#pragma once
#include "online_client.h"

struct CpuContext;

namespace FfccOnline {

void TalkHear(const Told& told);
void TalkFrame(CpuContext* ctx, const Scene& around, const std::string& area);
void TalkGone();                                         // the scene is thrown away
void TalkApart();                                        // on the world map everybody goes their own way
void TalkWindow(CpuContext* ctx);                        // CMesMenu::onCalc, for every message window
bool TalkHolding();                                      // our players wait for a friend
void TalkJoin(bool join = true, bool unlessNear = false);                // once the friends are in sight, stand beside them
bool TalkJoining();

} // namespace FfccOnline
