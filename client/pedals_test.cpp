// pedals.h without the game.
#include "pedals.h"
#include <cstdio>
using namespace pedals;
int bad = 0;
void ok(const char* what, bool is) { if (!is) ++bad; printf("%s %s\n", is ? "ok  " : "FAIL", what); }
int main() {
    Pedals p{-0.5f, 0.8f, 0.1f, true}, q;
    ok("read gives back what was packed", read(pack(p), q) && std::fabs(q.steer + 0.5f) < .01f && std::fabs(q.throttle - 0.8f) < .01f &&
                                              std::fabs(q.brake - 0.1f) < .01f && q.hand);
    p.throttle = -1;
    ok("backwards survives", read(pack(p), q) && q.throttle == -1.f);
    ok("four bytes are enough", read({0, 255, 0, 0}, q) && q.throttle == 1.f);
    ok("three are not", !read({0, 255, 0}, q));
    ok("not a number is nothing", pack({NAN, NAN, NAN, false}) == std::vector<uint8_t>({0, 0, 0, 0, 0}));
    ok("a small change waits", !differs(pack({0, .50f, 0, false}), pack({0, .53f, 0, false})));
    ok("a real one does not", differs(pack({0, .5f, 0, false}), pack({0, .6f, 0, false})));
    ok("standing still: nothing", guess(0, 0) == Pedals{});
    ok("steady at any speed: on the gas", guess(5, 0).throttle > .2f && guess(30, 0).throttle > .4f && guess(60, 0).throttle > .7f);
    ok("speeding up: more", guess(10, 4).throttle > guess(10, 0).throttle + .3f);
    ok("slowing a little: off the gas, no brake", guess(20, -2) == Pedals{});
    ok("slowing hard: brakes", guess(20, -6).brake > .5f && guess(20, -6).throttle == 0);
    ok("backwards: backwards", guess(-4, 0).throttle < 0 && guess(-4, 5).brake > 0);
    ok("a copy's brake never locks its wheels", forCopy({0, 0, 1, true}, 30).brake == kCopyBrake && !forCopy({0, 0, 1, true}, 30).hand);
    ok("gas and brake while moving: the gas counts", forCopy({0, 1, 1, false}, 20).brake == 0);
    printf(bad ? "%d FAILED\n" : "all ok\n", bad);
    return bad != 0;
}
