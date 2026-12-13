// held_test: who gives up in our game when another player holds someone (held.h), no game.
#include <cstdio>

#include "held.h"

using namespace held;
static int g_bad = 0;
static void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    g_bad += !ok;
}

int main() {
    check(!expired(DEAD, 250, false, false), "death after surrender still needs confirmation");
    check(expired(DEAD, 500, true, false), "confirmed local death ends matching");
    check(!expired(DEAD, 8000, true, true) && expired(DEAD, 30000, true, true), "temporary body has bounded lifetime");
    check(expired(HELD, kSilentMs, false, true) && expired(FREE, 0, false, true), "release on silence or explicit end");
    check(canStandIn(HELD, 900, 4, 1, 25, 25), "missing nearby clerk");
    check(!canStandIn(HELD, 900, 4, 1, 25, 26) && !canStandIn(HELD, 900, 4, 1, 0, 0), "reject different or unknown interiors");
    check(!canStandIn(HELD, 900, 21, 1, 25, 25) && !canStandIn(HELD, 900, 4, 4, 25, 25), "reject distant and upstairs events");
    check(!canStandIn(FREE, 900, 4, 1, 25, 25) && !canStandIn(DEAD, kSilentMs, 4, 1, 25, 25), "reject finished or stale events");
    float at[3] = {10, 10, 3};
    std::vector<Person> store = {{7, {10.5f, 10, 3}, false}, {9, {18, 10, 3}, false}, {9, {10, 10, 7}, false}};
    check(pick(store, 7, at) == 0, "the clerk at the same spot");
    check(pick(store, 9, at) == 1, "the same model further off goes before another one near");
    check(pick(store, 5, at) == 0, "another model at the spot, when the same is nowhere");
    check(pick(store, 0, at) == 0, "a test player's: whoever is nearest");
    store[0].taken = true;
    check(pick(store, 5, at) == -1, "nobody who fits: none, not someone across the store or a floor up");

    Ours s;
    uint64_t now = 10000;
    s.aimedAt = now;
    int said = 0;
    for (; now < 20000; now += 250) {  // held at gunpoint for 5 s, then the gun goes
        if (now < 15000) s.aimedAt = now;
        said += say(s, stateOf(s, false, false, false, false, false, now), now);
        if (now == 16000) check(s.said == HELD, "the gun just went: still held");
    }
    check(said == 6 && s.said == COWERS && !over(s, now), "held: said at once and every 2 s, then scared, not back to normal");
    check(stateOf(s, false, false, false, true, false, now) == FLEES && stateOf(s, false, false, true, true, false, now) == FIGHTS,
          "what the holder's game has them do goes first");
    check(stateOf(s, false, true, false, false, false, now) == HELD, "they go on giving up with the gun gone: held");
    check(say(s, stateOf(s, false, false, false, false, true, now), now) && s.said == FREE && over(s, now), "we left: it is over");
    check(say(s, DEAD, now) && !say(s, DEAD, now + 5000) && over(s, now), "dead: said once");
    Ours hit;
    hit.touchedAt = now;
    check(stateOf(hit, false, false, false, false, false, now) == FREE && !over(hit, now + 2000) && over(hit, now + 11000),
          "hit, and they do nothing: waited for, then forgotten");
    check(say(hit, stateOf(hit, false, false, true, false, false, now), now) && hit.said == FIGHTS, "hit, and they hit back: said");

    Theirs t;
    int up = 0, hands = 0;
    for (now = 1000; now < 1000 + 12000; now += 250) {
        What w = next(t, false, now);
        up += w == GIVE_UP, hands += w == HANDS_UP;
    }
    check(up == 2 && hands >= 2 && hands <= 4, "one who does not take the game's own order: hands up instead, kept up");
    check(next(t, true, now + 60000) == NOTHING, "one who gives up already is left alone");
    return g_bad ? 1 : 0;
}
