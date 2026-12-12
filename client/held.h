// The store's people in both games: who one player holds at gunpoint gives up in the other's game too. Pure decisions,
// no game calls (held_test.exe); heist.h does the rest.
//
// Each game has its own clerk in about the same spot, so no copy is made (there would be two behind one counter):
// the holder's game says "I hold someone like this, here", and the other picks its own person who fits.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace held {

enum : uint8_t { FREE = 0, HELD = 1, DEAD = 2 };
constexpr uint64_t kAimedMs = 1500;    // the gun off them this long: no longer held by the aim alone
constexpr uint64_t kAgainMs = 2000;    // said again this often while it lasts, for who comes in later
constexpr uint64_t kSilentMs = 7000;   // not heard of for this long: let go
constexpr float kSpotM = 4.0f;         // anyone this near the spot fits
constexpr float kSameM = 12.0f;        // the same model fits from further off (they walk about)
constexpr float kStoryM = 2.5f;        // across only: a floor up or down is someone else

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
    uint64_t aimedAt = 0, saidAt = 0;
    uint8_t said = FREE;
};
// `gives`: the game has them giving up by our own doing. Not when another player's game made them (then only our gun
// counts): two players would keep each other's clerk held for ever. True: say `s.said` now.
inline bool say(Ours& s, bool dead, bool gives, uint64_t now) {
    uint8_t is = dead ? DEAD : gives || (s.aimedAt && now - s.aimedAt < kAimedMs) ? HELD : FREE;
    if (is == s.said && (is != HELD || now - s.saidAt < kAgainMs)) return false;
    s.said = is;
    s.saidAt = now;
    return true;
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
