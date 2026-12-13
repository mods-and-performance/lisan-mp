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
    ok("not a number is nothing", pack({NAN, NAN, NAN, false}) == std::vector<uint8_t>({0, 0, 0, 0, 0, 0}));
    ok("a small change waits", !differs(pack({0, .50f, 0, false}), pack({0, .53f, 0, false})));
    ok("a real one does not", differs(pack({0, .5f, 0, false}), pack({0, .6f, 0, false})));
    ok("standing still: nothing", guess(0, 0) == Pedals{});
    ok("steady at any speed: on the gas", guess(5, 0).throttle > .2f && guess(30, 0).throttle > .4f && guess(60, 0).throttle > .7f);
    ok("speeding up: more", guess(10, 4).throttle > guess(10, 0).throttle + .3f);
    ok("slowing a little: off the gas, no brake", guess(20, -2) == Pedals{});
    ok("slowing hard: brakes", guess(20, -6).brake > .5f && guess(20, -6).throttle == 0);
    ok("backwards: backwards", guess(-4, 0).throttle < 0 && guess(-4, 5).brake > 0);
    ok("a copy's brake never locks its wheels", forCopy({0, 0, 1, true}, 30).brake == kCopyBrake && !forCopy({0, 0, 1, true}, 30).hand);
    ok("revs survive", (p.revs = 0.5f, read(pack(p), q)) && std::fabs(q.revs - 0.5f) < .01f && (p.revs = 0, read(pack(p), q)) && q.revs == 0);
    ok("an old game tells none", read({0, 255, 0, 0, 0}, q) && q.revs < 0);
    ok("a gear change is worth sending", differs(pack({0, 1, 0, false, .9f}), pack({0, 1, 0, false, .6f})));
    ok("rolling: never quite off the gas", forCopy({0, 0, 0, false}, 10).throttle == kGasFloor && forCopy({0, 0, 0, false}, -10).throttle == -kGasFloor);
    ok("braking or standing: off it", forCopy({0, 0, 1, false}, 10).throttle == 0 && forCopy({0, 0, 0, false}, 1).throttle == 0);
    ok("held: no gas, handbrake; brake lights only with a driver", hold(true).throttle == 0 && hold(true).hand && hold(true).brake == 1 &&
                                                                      hold(false).hand && hold(false).brake == 0);
    Pedals gas{0, 1, 0, false, .8f}, idle{0, 0, 0, false, 0}, old{0, 1, 0, false};
    ok("gas: at least the driver's revs", soundOf(gas, gas, .8f).gas > 0 && soundOf(gas, gas, .8f).revs == .8f);
    ok("revving on the spot is heard", soundOf(gas, hold(true), .8f).gas > 0);
    ok("braking: the driver's revs", soundOf({0, 0, 1, false, .5f}, {0, 0, .2f, false}, .5f).gas < 0);
    ok("idling, or not told: left alone", soundOf(idle, hold(true), 0).gas == 0 && soundOf(old, old, .8f).gas == 0);
    float rv = 0;
    for (int i = 0; i < 18; ++i) rv = smooth(rv, 1, 1.f / 60);
    ok("revs follow within 0.3 s", rv > .95f && rv < 1);
    ok("gas and brake while moving: the gas counts", forCopy({0, 1, 1, false}, 20).brake == 0);
    printf(bad ? "%d FAILED\n" : "all ok\n", bad);
    return bad != 0;
}
