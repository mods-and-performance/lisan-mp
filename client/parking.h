// When a car copy stands still. On its way it is steered to its pose every frame; parked, it is held there by its
// brakes and left alone. It parks on its spot, not near it (12-12: it stopped up to 1.5 m off, crept on in gear, was
// pulled back, crept on again), and stays until its owner really moves or something shoves it.
#pragma once
#include <cstdint>

namespace parking {

constexpr float kStill = 0.2f, kMoves = 0.35f;   // m/s of the owner's car: below it stands, above it goes again
constexpr float kThere = 0.08f;                  // m off its spot: near enough to let go
constexpr float kShoved = 0.3f;                  // m further off than where it parked: back to it
constexpr float kNear = 1.5f;                    // m: something in the way: it parks there after kTry
constexpr uint64_t kTry = 2000;

struct Parking {
    bool on = false;
    float at = 0;         // how far off it parked
    uint64_t since = 0;   // trying since
    // speed: the owner's car; off: the copy to its spot, across; level: its height is right.
    bool step(float speed, float off, bool level, uint64_t now) {
        if (on) {
            on = speed < kMoves && off < at + kShoved && level;
            since = 0;
            return on;
        }
        if (!(speed < kStill && off < kNear && level)) {
            since = 0;
            return false;
        }
        if (!since) since = now;
        if (off < kThere || now - since >= kTry) {
            on = true;
            at = off;
        }
        return on;
    }
};

}  // namespace parking
