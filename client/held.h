// The store's people in both games: who one player holds at gunpoint gives up in the other's game too. Pure decisions,
// no game calls (held_test.exe); heist.h does the rest.
//
// Prefer an existing clerk. A missing one may get a temporary copy after local streaming settles.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace held {

// COWERS: no gun on them any more, and they stay scared while the one who held them is there: a robbery is not over
// because the gun went down. FLEES and FIGHTS: what the holder's game had them do.
enum : uint8_t { FREE = 0, HELD = 1, DEAD = 2, COWERS = 3, FLEES = 4, FIGHTS = 5 };
constexpr uint64_t kAimedMs = 1500;    // the gun off them this long: no longer held by the aim alone
constexpr uint64_t kAgainMs = 2000;    // said again this often while it lasts, for who comes in later
constexpr uint64_t kSilentMs = 7000;   // not heard of for this long: let go
constexpr float kSpotM = 4.0f;         // anyone this near the spot fits
constexpr float kSameM = 12.0f;        // the same model fits from further off (they walk about)
constexpr float kStoryM = 2.5f;        // across only: a floor up or down is someone else

inline bool canStandIn(uint8_t state, uint64_t silent, float distance, float height, int inside, int there) {
    return state > FREE && state <= FIGHTS && silent < kSilentMs && distance <= 20.f &&
           std::fabs(height) <= kStoryM && inside != 0 && inside == there;
}
inline bool expired(uint8_t state, uint64_t silent, bool deathApplied, bool copy) {
    if (state == FREE) return true;
    if (state == DEAD && deathApplied) return !copy || silent >= 30000;
    return silent >= kSilentMs;
}

struct Person { uint64_t model = 0; float at[3] = {}; bool taken = false; };

// Which of ours is the one held in the other's game; -1: none fits. model 0 (a test player): whoever is nearest.
inline int pick(const std::vector<Person>& ours, uint64_t model, const float at[3]) {
    int best = -1;
    float bestD = 1e9f;
    for (size_t i = 0; i < ours.size(); ++i) {
        const Person& p = ours[i];
        float d = std::hypot(p.at[0] - at[0], p.at[1] - at[1]);
        bool same = p.model == model || !model;
        if (p.taken || std::fabs(p.at[2] - at[2]) > kStoryM || d > (same ? kSameM : kSpotM)) continue;
        if (!same) d += kSameM;  // one of another model only when the same model is not there
        if (d < bestD) bestD = d, best = static_cast<int>(i);
    }
    return best;
}

// One we hold, or held: what to tell the others.
struct Ours {
    uint64_t aimedAt = 0, touchedAt = 0, saidAt = 0;  // touched: hit or shot
    uint8_t said = FREE;
};
constexpr uint64_t kTouchedMs = 10000;  // what they do about a blow shows within this
// What they do now. `gives`, `fights`, `flees`: the game's word, by our own doing. Not when another player's game made
// them (then only our gun counts): two players would keep each other's clerk held for ever. `left`: we are not in there
// any more.
inline uint8_t stateOf(const Ours& s, bool dead, bool gives, bool fights, bool flees, bool left, uint64_t now) {
    if (dead) return DEAD;
    if (left) return FREE;
    if (gives || (s.aimedAt && now - s.aimedAt < kAimedMs)) return HELD;
    if (fights) return FIGHTS;
    if (flees) return FLEES;
    return s.said == FREE ? FREE : COWERS;
}
// True: say it now (a change, or again while it lasts).
inline bool say(Ours& s, uint8_t is, uint64_t now) {
    if (is == s.said && (is == FREE || is == DEAD || now - s.saidAt < kAgainMs)) return false;
    s.said = is;
    s.saidAt = now;
    return true;
}
// Nothing more to say of them.
inline bool over(const Ours& s, uint64_t now) {
    return s.said == DEAD || (s.said == FREE && !(s.touchedAt && now - s.touchedAt < kTouchedMs));
}

// One another player holds, in our game: how to make them show it.
struct Theirs {
    uint64_t askedAt = 0;
    int tries = 0;
};
enum What { NOTHING, GIVE_UP, HANDS_UP };
// `gives`: they give up already. The game's own task twice, then hands up, given again before it runs out.
inline What next(Theirs& t, bool gives, uint64_t now) {
    if (gives) return NOTHING;
    if (t.askedAt && now - t.askedAt < (t.tries > 2 ? 3500u : 1500u)) return NOTHING;
    t.askedAt = now;
    return ++t.tries > 2 ? HANDS_UP : GIVE_UP;
}

}  // namespace held
