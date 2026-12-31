#include "guest_clock.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>

namespace {
struct Pace { GuestClock::time_point real, guest; int speed; };
int AtFirst() {
    static const int speed = [] { const char* const s = std::getenv("WIICOMPILED_SPEED"); return s ? std::clamp(std::atoi(s), 1, 8) : 1; }();
    return speed;
}
std::atomic<const Pace*>& Now() {
    static std::atomic<const Pace*> pace{[] { const auto t = GuestClock::Real::now(); return new Pace{t, t, AtFirst()}; }()};
    return pace;
}
}

bool GuestClock::EverFaster() { return AtFirst() != 1; }
int GuestClock::Speed() { return Now().load()->speed; }
GuestClock::time_point GuestClock::now() {
    const Pace* const p = Now().load();
    return p->guest + (Real::now() - p->real) * p->speed;
}
GuestClock::time_point GuestClock::RealTime(time_point guest) {
    const Pace* const p = Now().load();
    return p->real + (guest - p->guest) / p->speed;
}
void GuestClock::Change(int speed) {
    static std::mutex one;
    const std::lock_guard lock(one);
    if (AtFirst() == 1 || speed < 1 || speed > 8 || speed == Speed()) return;      // whoever started at normal speed may play with others and stays there
    const Pace* const p = Now().load();
    const time_point real = Real::now();
    Now().store(new Pace{real, p->guest + (real - p->real) * p->speed, speed});    // the old one stays: somebody may be reading it
}
