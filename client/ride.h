// How high a car's middle sits over the ground on its wheels, measured on the real car by the game that has it, and
// sent with its model (APPEARANCE, bytes 10-11, cm). The others put their copy that high over THEIR ground: the two
// games' floors are not always at the same height (2026-12-12: wheels sunk in the ground).
// No game in here: ride_test.cpp tries it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

constexpr uint8_t kCarOnGround = 1;  // a car's pose flags, bit 0: on its wheels (its height is the ground's, not a jump's)
struct Ride {
    float m = 0;        // 0: not known yet
    int n = 0;
    float other = 0;    // readings that keep saying something else: believed once there are kSwitch of them in a row
    int otherN = 0;
    uint16_t told = 0;  // cm, as last sent
    static constexpr int kSwitch = 30;
    // One look at the real car. True: on its wheels.
    // The first readings may be wrong (a car still loading or just put down). They used to be kept for good, as later
    // ones 0.3 m off were ignored: a friend's car was told 0.72 m, sat at 0.27, and bounced in our game (2026-12-12).
    bool look(float agl, float vz, float pitch, float roll) {
        bool upright = std::fabs(pitch) < 0.4f && std::fabs(roll) < 0.4f;
        if (agl > 0.15f && agl < 3.0f && std::fabs(vz) < 0.15f && std::fabs(pitch) < 0.1f && std::fabs(roll) < 0.1f) {
            if (!n || std::fabs(agl - m) < 0.12f) {
                m = n ? m + (agl - m) / static_cast<float>(std::min(n + 1, 40)) : agl;
                ++n;
                otherN = 0;
            } else {
                if (otherN && std::fabs(agl - other) < 0.08f) {
                    ++otherN;
                    other += (agl - other) / static_cast<float>(otherN);
                } else {
                    other = agl;
                    otherN = 1;
                }
                if (otherN >= kSwitch) {
                    m = other;
                    n = otherN;
                    otherN = 0;
                }
            }
        }
        return n >= 10 && upright && agl > 0.0f && agl < m + 0.25f;
    }
    bool news() const { return n >= 10 && std::abs(static_cast<int>(m * 100.0f + 0.5f) - told) >= 3; }
    void put(std::vector<uint8_t>& d) {
        if (n < 10) return;
        told = static_cast<uint16_t>(m * 100.0f + 0.5f);
        d[10] = static_cast<uint8_t>(told & 0xFF), d[11] = static_cast<uint8_t>(told >> 8);
    }
};
