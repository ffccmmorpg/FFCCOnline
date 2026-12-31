// The caravan's options: how prizes and loot are shared, how many may play, the moogle, the chalice's circle. They belong to the
// caravan, so everybody's copy has them; its host changes them, in camp (online_menu.cpp) or on the way (here).
#pragma once
#include "online_client.h"

#include <string>

struct CpuContext;

namespace FfccOnline {

constexpr int kOptions = 5;
const char* OptionName(int row);
std::string OptionValue(const Caravan& c, int row);
inline bool FastMoogle(const Caravan& c) { return c.pace > 100; }
std::string OptionHelp(const Caravan& c, int row);
bool OptionStep(Caravan& c, int row, int by);           // to the next or the one before
bool SameOptions(const Caravan& a, const Caravan& b);
void TakeOptions(Caravan& to, const Caravan& from);

const Caravan& OptionsNow();                            // what counts on this journey; without one, as in the original
void OptionsFrame();                                    // the host may have changed them
void OptionsPads(CpuContext* ctx, bool may);                             // after the controllers were read; may: Z opens the page
void OptionsDraw(CpuContext* ctx, bool invite);         // invite: say that there is one

} // namespace FfccOnline
