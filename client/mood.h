// What one of the game's people does about a player who does something to them: pure decisions, no game calls
// (mood_test.exe). people.h does the rest, held.h the people of a store.
#pragma once
#include <cstdint>

#include "held.h"

namespace mood {

enum : uint8_t { AIM = 0, BLOW = 1, SHOT = 2 };  // proto/src/heist.rs, HURT_*
constexpr uint64_t kLookMs = 700;     // the game's own reaction is waited for this long before we order one
constexpr uint64_t kSureMs = 1500;    // after an order: whether it took
constexpr uint64_t kAgainMs = 15000;  // nobody is ordered to run again sooner than this

// Who hits back: 2 of 5, always the same ones (`who`: their number).
inline bool brave(uint32_t who) { return (who * 2654435761u >> 16) % 5 < 2; }

// A gun makes everyone run; a blow makes the brave hit back, and who fights already goes on.
inline uint8_t wants(uint8_t how, uint32_t who, uint8_t now) {
    if (how != BLOW) return held::FLEES;
    return now == held::FIGHTS || brave(who) ? held::FIGHTS : held::FLEES;
}

// Something was done to them: when to look, and what to order if the game did nothing by itself.
struct React {
    uint8_t want = held::FREE;
    uint64_t lookAt = 0, orderedAt = 0;
    bool checked = true;
};
enum Do { NOTHING, ORDER, OWN, TOOK, FAILED };  // OWN: the game had them react by itself; TOOK, FAILED: our order
inline void happened(React& r, uint8_t want, uint64_t now) {
    if (r.want == want && r.orderedAt && now - r.orderedAt < kAgainMs && want == held::FLEES) return;  // runs already
    if (!r.checked && r.want == want) return;  // a blow on a blow: looked at soon
    r.want = want;
    r.lookAt = now + kLookMs;
    r.orderedAt = 0;
    r.checked = false;
}
// `is`: what they do now.
inline Do next(React& r, uint8_t is, uint64_t now) {
    if (r.checked || now < r.lookAt) return NOTHING;
    bool does = is == held::FLEES || is == held::FIGHTS || is == held::DEAD;
    if (r.orderedAt) {
        r.checked = true;
        return does ? TOOK : FAILED;
    }
    if (does) {
        r.checked = true;
        r.orderedAt = now;
        return OWN;
    }
    r.orderedAt = now;
    r.lookAt = now + kSureMs;
    return ORDER;
}

}  // namespace mood
