// Is there a newer game than this one? Asks GitHub for the latest published release, in the background.
#pragma once
#include <string>

namespace FfccOnline {

void LookForUpdate();                      // at the title: asks, but not again within half an hour
std::string NewerGame();                   // its version; empty: none, or GitHub did not answer
void OpenDownloads();                      // the page of the latest release, in the player's browser

} // namespace FfccOnline
