// aim_order_test: when a copy is told to raise its gun (aim_order.h), no game.
#include <cstdio>
#include <cstring>

#include "aim_order.h"

using namespace aimorder;
static int g_bad = 0;
static void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    g_bad += !ok;
}
struct Run { int stand = 0, walk = 0, end = 0; };
// `ms` of 60 frames a second; `f` sets the input of each frame.
template <class F>
static Run run(State& s, uint64_t& now, int ms, F f) {
    Run r;
    for (uint64_t until = now + ms; now < until; now += 16) {
        In in;
        in.want = true;
        in.at[1] = 12;
        f(in, now);
        What w = step(s, in, now);
        r.stand += w == STAND, r.walk += w == WALK, r.end += w == END;
    }
    return r;
}

int main() {
    uint64_t now = 1000;
    State s;
    Run r = run(s, now, 10000, [](In& in, uint64_t t) { in.at[0] = t / 200 % 2 ? 0.02f : 0.0f; });
    check(r.stand == 1 && !r.walk && !r.end, "standing, the aim still: one order in 10 s (each one starts the raise over)");

    r = run(s, now, 400, [](In& in, uint64_t) { in.want = false; });
    check(s.on && !r.end, "the aim flag gone for 0.4 s: the gun stays up");
    r = run(s, now, 3000, [](In& in, uint64_t) { in.want = false; });
    check(!s.on && r.end == 1, "the aiming over: ended once");

    s = State{};
    uint64_t t0 = now;
    r = run(s, now, 10000, [&](In& in, uint64_t t) {
        float a = static_cast<float>(t - t0) / 10000.0f * 3.0f;
        in.at[0] = 12 * std::sin(a), in.at[1] = 12 * std::cos(a);
    });
    check(r.stand > 5 && r.stand <= 15, "the aim turns slowly through 170 degrees: followed, never more than every 0.7 s");
    r = run(s, now, 1000, [](In& in, uint64_t) { in.at[1] = -12, in.at[0] = 12; });
    check(r.stand == 1, "a quick turn: followed once");

    s = State{};
    t0 = now;
    r = run(s, now, 10000, [&](In& in, uint64_t t) {
        in.vel[0] = 1.4f;
        in.cur[0] = in.pos[0] = 1.4f * static_cast<float>(t - t0) / 1000.0f;
        in.at[0] = in.pos[0] + 2, in.at[1] = 60;
    });
    check(r.walk >= 2 && r.walk <= 8 && !r.stand, "walking while aiming: the walking order, a new one every few metres");
    float end = s.goal[0];
    check(end > 14 && s.on && s.walking, "... ahead of the copy");
    float stop = 1.4f * 10;
    float cx = stop - 1.5f;
    r = run(s, now, 3000, [&](In& in, uint64_t) {  // it stopped; the copy is 1.5 m behind and walks to the order's goal
        in.pos[0] = stop;
        if (s.walking) cx += (s.goal[0] > cx ? 1.0f : -1.0f) * std::fmin(1.4f * 0.016f, std::fabs(s.goal[0] - cx));
        in.cur[0] = cx;
        in.at[0] = stop + 2, in.at[1] = 60;
    });
    check(s.on && !s.walking && std::fabs(cx - stop) < 0.5f, "it stops: the copy goes on to its spot and stands there, gun up");

    float cur[3] = {10, 10, 1}, at[3] = {10, 30, 2}, g[3];
    standGoal(cur, at, g);
    check(std::fabs(g[1] - 14) < 0.01f && std::fabs(g[0] - 10) < 0.01f && g[2] == 1, "standing, the go-to goal is 4 m toward the aim point");
    standGoal(cur, cur, g);
    check(std::hypot(g[0] - 10, g[1] - 10) > 3.9f, "... and never the spot itself");

    WeaponTask w(at);
    float back[3];
    int32_t ms;
    std::memcpy(back, w.b + 0x30, 12);
    std::memcpy(&ms, w.b + 0x40, 4);
    check(back[1] == 30 && ms == -1 && w.b[0] == 0 && w.b[0x5C] == 1, "the weapon task's block: aim, the point, until told otherwise");
    return g_bad ? 1 : 0;
}
