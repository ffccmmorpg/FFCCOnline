// What the game asks GitHub, in the background: is there a newer game than this one, and which servers are there today?
#pragma once
#include <cstddef>
#include <string>

namespace FfccOnline {

void LookForUpdate();                      // at the title: asks, but not again within half an hour
std::string NewerGame();                   // its version; empty: none, or GitHub did not answer
void OpenDownloads();                      // the page of the latest release, in the player's browser
std::string Download(const std::string& address, size_t most);     // waits for it; empty: no answer, or longer than most bytes

} // namespace FfccOnline
