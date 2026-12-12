// When another player's copy is told to raise its gun, and how: pure decisions, no game calls (aim_order_test.exe).
// vimp.cpp turns them into the game's tasks.
//
// What was learned the hard way, here and by others (see THIRD_PARTY.md, "Findings used"):
// - The walk-while-aiming task ends at once when its goal is where the ped stands, and the arms stay down. Standing,
//   it needs a goal a few metres ahead and speed 0 (ReVIved-MP's test of 2026-12-07), or the weapon task, which has
//   no goal (VI:MP upstream).
// - Given again every 0.4 s it starts over each time and the gun never gets up: so only when something changed.
// - Any other order (a walk, a stand) replaces it: while a copy aims, follow.h's orders are not given.
#pragma once
#include <cmath>
#include <cstdint>

namespace aimorder {

constexpr uint64_t kHoldMs = 600;       // the aim flag drops for a moment now and then: the gun stays up this long
constexpr uint64_t kMinMs = 700;        // never again sooner than this, but for a big turn
constexpr uint64_t kBigTurnMs = 300;
constexpr float kTurn = 0.10f;          // the aim turned this much (~6 deg): given again
constexpr float kBigTurn = 0.45f;       // ~26 deg
constexpr float kAheadM = 6.0f;         // walking: the goal this far along the way
constexpr float kNearGoalM = 2.5f;      // ... and a new one this close to it
constexpr float kWayTurn = 0.45f;       // ... or when the way turned this much
constexpr float kStandGoalM = 4.0f;     // standing, go-to way: the goal this far toward the aim point

struct In {
    bool want = false;       // its player aims (or just shot), it has a gun in hand, it is alive and on foot
    float cur[3] = {};       // where the copy is
    float pos[3] = {};       // where its player is, and how fast it goes
    float vel[3] = {};
    float at[3] = {};        // the aim point
};

struct State {
    uint64_t wanted = 0;     // when it last was to aim (0: it does not)
    uint64_t given = 0;      // when the order was given
    bool on = false, walking = false;
    float at[3] = {}, goal[3] = {};
};

enum What { NOTHING, STAND, WALK, END };

inline float turn(float ax, float ay, float bx, float by) {
    float d = std::fabs(std::atan2(ay, ax) - std::atan2(by, bx));
    return d > 3.14159265f ? 6.2831853f - d : d;
}

// The goal of the go-to way for a standing copy: ahead of it, so that the task never ends.
inline void standGoal(const float cur[3], const float at[3], float out[3]) {
    float dx = at[0] - cur[0], dy = at[1] - cur[1], d = std::sqrt(dx * dx + dy * dy);
    bool ok = d > 0.1f;
    out[0] = cur[0] + (ok ? dx / d * kStandGoalM : 0);
    out[1] = cur[1] + (ok ? dy / d * kStandGoalM : kStandGoalM);
    out[2] = cur[2];
}

// One frame. STAND, WALK: give that order now, to s.goal (walking) and s.at. END: the aiming is over, clear its
// tasks. While s.on, the walk and stand orders of follow.h must not be given.
inline What step(State& s, const In& in, uint64_t now) {
    if (in.want) s.wanted = now;
    if (!s.wanted || now - s.wanted > kHoldMs) {
        bool was = s.on;
        s = State{};
        return was ? END : NOTHING;
    }
    if (!in.want && !s.on) return NOTHING;
    float ex = in.pos[0] - in.cur[0], ey = in.pos[1] - in.cur[1], err = std::sqrt(ex * ex + ey * ey);
    float speed = std::sqrt(in.vel[0] * in.vel[0] + in.vel[1] * in.vel[1]);
    bool moving = speed > 0.5f;
    bool walking = s.on && s.walking ? speed > 0.3f || err > 0.35f : moving || err > 0.9f;
    float goal[3] = {in.pos[0], in.pos[1], in.pos[2]};
    if (moving)
        for (int i = 0; i < 2; ++i) goal[i] += in.vel[i] / speed * kAheadM;
    bool give = !s.on || walking != s.walking;
    uint64_t since = now - s.given;
    if (!give) {
        float t = turn(s.at[0] - in.cur[0], s.at[1] - in.cur[1], in.at[0] - in.cur[0], in.at[1] - in.cur[1]);
        float up = std::fabs(in.at[2] - s.at[2]) / std::fmax(std::hypot(in.at[0] - in.cur[0], in.at[1] - in.cur[1]), 1.0f);
        t = std::fmax(t, up);
        give = (t > kTurn && since >= kMinMs) || (t > kBigTurn && since >= kBigTurnMs);
        if (walking && since >= kMinMs) {
            float gx = s.goal[0] - in.cur[0], gy = s.goal[1] - in.cur[1];
            bool near_ = std::sqrt(gx * gx + gy * gy) < kNearGoalM;
            if (moving) give = give || near_ || turn(gx, gy, goal[0] - in.cur[0], goal[1] - in.cur[1]) > kWayTurn;
            else give = give || std::hypot(s.goal[0] - goal[0], s.goal[1] - goal[1]) > 0.5f;  // it stopped: to its spot
        }
    } else if (s.on && since < kBigTurnMs) {
        give = false;  // it starts and stops in small steps: not at each one
    }
    if (!give) return NOTHING;
    s.on = true;
    s.walking = walking;
    s.given = now;
    for (int i = 0; i < 3; ++i) s.at[i] = in.at[i], s.goal[i] = goal[i];
    return walking ? WALK : STAND;
}

// TASK_SHOOT_WITH_WEAPON's parameter block, to aim and hold: the mode (0 aims, 1 fires), the point, how long in ms
// (-1: until told otherwise), and two fields the game's own orders always set.
struct alignas(16) WeaponTask {
    uint8_t b[0x70] = {};
    explicit WeaponTask(const float at[3]) {
        put(0x00, 0);
        for (int i = 0; i < 3; ++i) putF(0x30 + 4 * i, at[i]);
        put(0x40, 0xFFFFFFFFu);
        putF(0x50, 1.0f);
        put(0x5C, 1);
    }
    void put(int o, uint32_t v) {
        for (int i = 0; i < 4; ++i) b[o + i] = static_cast<uint8_t>(v >> (8 * i));
    }
    void putF(int o, float f) {
        union { float f; uint32_t u; } x{f};
        put(o, x.u);
    }
};

}  // namespace aimorder
