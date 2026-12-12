// ride_test: how a car's height over the ground is learned (ride.h), no game.
#include <cstdio>

#include "ride.h"

static int g_bad = 0;
static void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    g_bad += !ok;
}
static void feed(Ride& r, float agl, int times, float vz = 0) {
    for (int i = 0; i < times; ++i) r.look(agl + (i % 2 ? 0.01f : -0.01f), vz, 0, 0);
}
static bool is(float a, float b) { return std::fabs(a - b) < 0.03f; }

int main() {
    Ride a;
    feed(a, 0.53f, 60);
    check(is(a.m, 0.53f) && a.news(), "a steady car is learned and told");
    std::vector<uint8_t> d(16, 0);
    a.put(d);
    check(!a.news() && (d[10] | d[11] << 8) == a.told, "told once");

    Ride b;  // the friend's car: 0.72 m while it loaded, 0.27 m from then on
    feed(b, 0.72f, 15);
    b.put(d);
    feed(b, 0.27f, 60);
    check(is(b.m, 0.27f) && b.news(), "a wrong first height is given up, and the right one told");

    Ride c;
    feed(c, 0.50f, 60);
    for (int i = 0; i < 50; ++i) feed(c, 0.85f, 5), feed(c, 0.50f, 3);
    check(is(c.m, 0.50f), "kerbs and bumps do not change it");
    feed(c, 1.40f, 200, 3.0f);
    check(is(c.m, 0.50f), "a jump does not change it");
    check(!c.look(1.40f, 3.0f, 0, 0) && c.look(0.50f, 0, 0, 0), "in the air and on its wheels are told apart");
    return g_bad ? 1 : 0;
}
