// Widescreen, see ffcc_wide.cpp.
#pragma once
#include <cstdint>

namespace FfccWide {
float Factor();                                         // how much wider than 4:3 the picture is, 1: not at all
void Surface(uint32_t width, uint32_t height);          // at the start of every picture: what it is shown on
bool Enabled();
void SetEnabled(bool on);
bool Whole();                                           // in a Screen scope

// While one of these lives, 640 x 448 is the whole picture and the camera is as wide as it: for what covers the screen
// and for effects that use a copy of it. Middle takes that back within one.
class Scope {
public:
    explicit Scope(bool whole, bool wanted = true);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    bool m_changed;
};
struct Screen : Scope { explicit Screen(bool wanted = true) : Scope(true, wanted) {} };
struct Middle : Scope { explicit Middle(bool wanted = true) : Scope(false, wanted) {} };

// While this lives, what is drawn like a menu stands this far to the side: -1 at the left edge of the screen, 1 at the right.
class Side {
public:
    explicit Side(int side);
    ~Side();
    Side(const Side&) = delete;
    Side& operator=(const Side&) = delete;
};

// While this lives, a camera's picture is pulled to the width of the screen: for a copy of the screen on a model of its own.
class Pulled {
public:
    explicit Pulled(bool wanted);
    ~Pulled();
    Pulled(const Pulled&) = delete;
    Pulled& operator=(const Pulled&) = delete;
private:
    bool m_on;
};

void MiddleAgain(bool whole);                           // gx_transform.cpp: the drawing of menus follows the scope
void Cover(bool on);                                    // gx_transform.cpp: what is drawn flat next covers the screen
void MenuView(bool on);                                 // gx_transform.cpp: the viewport set next is a window in a menu
} // namespace FfccWide
