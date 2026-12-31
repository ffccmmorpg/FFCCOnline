// The clock the game lives by. Tests may let it run faster than the wall's: WIICOMPILED_SPEED=<1..8>.
// Everything that counts time for the game (retraces, the time base, sleeping threads, sound) reads this one;
// what counts it for people or the network (menus of ours, the connection to a server) stays with the real one.
#pragma once
#include <chrono>

struct GuestClock {
    using Real = std::chrono::steady_clock;
    using duration = Real::duration;
    using rep = Real::rep;
    using period = Real::period;
    using time_point = Real::time_point;
    static constexpr bool is_steady = true;

    static int Speed();                                        // 1 unless a test asks for more
    static bool EverFaster();                                  // it began fast, whatever it is now
    static void Change(int speed);                             // during a test that began fast: slower for a look by hand, and fast again
    static time_point now();
    static time_point RealTime(time_point guest);              // when the wall's clock gets there
};
