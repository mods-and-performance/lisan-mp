// The crew is wanted together (docs/HEIST.md, MSG_WANTED): which of our stars are our own doing and which came with
// another's. Only our own are passed on by the server; else two players would keep each other wanted for good.
// No game in here: shared_stars_test.cpp.
#pragma once
#include <algorithm>
#include <cstdint>

namespace sharedstars {

// Interior checks run every 500 ms. Allow a delayed wanted level or robbery
// view to arrive after leaving, and require sustained zero before clearing.
struct Pursuit {
    uint64_t until = 0;

    bool update(uint64_t now, bool eligible, bool active, int stars) {
        if (!eligible) until = 0;
        else if (active || (until && stars > 0)) until = now + 5000;
        else if (now >= until) until = 0;
        return now < until;
    }
};

constexpr int kTries = 5;
constexpr uint64_t kAgainMs = 1000;

struct State {
    int last = 0;    // our game's level, as last read
    int earned = 0;  // of those, our own doing
    int given = 0;   // up to here a rise may be one we asked the game for: not ours
    int want = 0;    // still to be brought up to this; not asked for yet while `tries` is 0
    int tries = 0;
    uint64_t next = 0;
};

// Someone of the crew near us has this many.
inline void asked(State& s, int stars) {
    if (stars <= s.last || stars <= s.want) return;  // a lower one does not take the place of one under way
    s.want = stars;
    s.tries = 0, s.next = 0;
}

// Our game's level now.
inline void see(State& s, int stars) {
    if (stars > s.last && stars > s.given) s.earned = stars;
    s.earned = std::min(s.earned, stars);
    if (s.want && stars >= s.want) s.want = 0;
    if (!s.want) s.given = std::min(s.given, stars);  // it is there, or over: a rise after a fall is our own
    s.last = stars;
}

// Whether to raise our game's level to `want` now. `may`: the game's police are on.
inline bool raise(State& s, bool may, uint64_t now) {
    if (!s.want || now < s.next) return false;
    if (s.tries >= kTries) {  // the game does not want to: what comes next is our own
        s.want = 0;
        s.given = std::min(s.given, s.last);
        return false;
    }
    ++s.tries;
    s.next = now + kAgainMs;
    if (may) s.given = std::max(s.given, s.want);  // only now can a rise be this one
    return may;
}

}  // namespace sharedstars
