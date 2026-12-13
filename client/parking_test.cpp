// parking.h without the game.
#include "parking.h"
#include <cmath>
#include <cstdio>
using namespace parking;
int bad = 0;
void ok(const char* what, bool is) { if (!is) ++bad; printf("%s %s\n", is ? "ok  " : "FAIL", what); }
int main() {
    Parking p;
    ok("moving: not parked", !p.step(5, 0, true, 1000));
    ok("still but 1 m off: not yet", !p.step(0, 1.f, true, 2000));
    ok("on its spot: parked", p.step(0, 0.05f, true, 2100));
    ok("a small shake of the owner's car: stays", p.step(0.3f, 0.2f, true, 2200));
    ok("the owner goes: goes", !p.step(0.5f, 0.1f, true, 2300));
    p = {};
    ok("in the way: tries", !p.step(0, 0.9f, true, 1000) && !p.step(0, 0.9f, true, 2500));
    ok("then parks where it got to", p.step(0, 0.9f, true, 3000) && p.step(0, 1.1f, true, 3100));
    ok("shoved from there: back", !p.step(0, 1.3f, true, 3200));
    ok("and tries anew, not parked at once", !p.step(0, 1.3f, true, 3300));
    ok("sunk into the ground: lifted out first", !Parking{}.step(0, 0, false, 1000));

    // The whole stop: the copy follows 0.6 m behind at 60 frames a second, pulled 3 1/s as vimp.cpp does, and creeps
    // on at 0.3 m/s when let go without brakes (held: not at all).
    Parking q;
    float x = -0.6f, worst = 0;
    int changes = 0;
    bool was = false;
    for (int i = 0; i < 60 * 20; ++i) {
        bool on = q.step(0, std::fabs(x), true, 1000 + i * 1000ull / 60);
        if (on != was) ++changes, was = on;
        if (!on) x += -x * 3.f / 60;
        if (i > 120) worst = std::fmax(worst, std::fabs(x));
    }
    ok("twenty seconds standing: parks once, within 10 cm", changes == 1 && worst < 0.1f);
    printf(bad ? "%d FAILED\n" : "all ok\n", bad);
    return bad != 0;
}
