// mood_test: what the game's people do about a blow or a gun (mood.h), no game.
#include <cstdio>

#include "mood.h"

using namespace mood;
static int g_bad = 0;
static void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    g_bad += !ok;
}

int main() {
    int n = 0;
    for (uint32_t i = 1000; i < 2000; ++i) n += brave(i);
    check(n > 330 && n < 470, "about 2 of 5 hit back");
    uint32_t hero = 1000, other = 1000;
    while (!brave(hero)) ++hero;
    while (brave(other)) ++other;
    check(wants(BLOW, hero, held::FREE) == held::FIGHTS && wants(BLOW, other, held::FREE) == held::FLEES, "a blow: the brave fight, the rest run");
    check(wants(BLOW, other, held::FIGHTS) == held::FIGHTS, "who fights goes on fighting");
    check(wants(SHOT, hero, held::FIGHTS) == held::FLEES && wants(AIM, hero, held::FREE) == held::FLEES, "a gun: everyone runs");

    React r;
    happened(r, held::FLEES, 1000);
    check(next(r, held::FREE, 1200) == NOTHING, "the game has a moment to do it itself");
    check(next(r, held::FLEES, 1700) == OWN && next(r, held::FLEES, 1800) == NOTHING, "it did: no order");
    happened(r, held::FLEES, 3000);
    check(next(r, held::FREE, 4000) == NOTHING, "they ran a moment ago: not again");

    r = React{};
    happened(r, held::FIGHTS, 1000);
    happened(r, held::FIGHTS, 1500);
    check(next(r, held::FREE, 1700) == ORDER, "nothing by itself: ordered, a second blow does not put it off");
    check(next(r, held::FREE, 2000) == NOTHING && next(r, held::FIGHTS, 3200) == TOOK, "and looked at after");
    happened(r, held::FIGHTS, 5000);
    check(next(r, held::FREE, 5700) == ORDER && next(r, held::FREE, 7200) == FAILED, "hit again later: ordered again, and said when it fails");
    std::printf("mood_test: %s\n", g_bad ? "FAILED" : "all ok");
    return g_bad != 0;
}
