// "Join" on the server's web page: ffcconline://join/<door>?s=<server>&p=<password>. Windows starts the game with the link;
// when one runs already, it gets the link instead.
#pragma once
#include <string>

namespace FfccOnline {

struct JoinLink { std::string door, server, password; };
bool ReadLink(const std::string& text, JoinLink& out);

bool TakeLink(JoinLink& out);       // the link this game was started with, or one that has come since
void ShowWindow();                  // in front of the browser

} // namespace FfccOnline

// First thing in main. False: nothing more to do here, another game has the link.
bool FfccLinkStart(int& argc, char** argv);
