// Pure logic for interaction points (prompts_test.exe). No game calls.
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

namespace prompts_pick {

struct Point {
    uint32_t id = 0;
    float at[3] = {};
    float radius = 1.5f;
    uint32_t bucket = 0;
    bool enabled = true;
};

inline float dist2(float ax, float ay, float az, const float b[3]) {
    float dx = ax - b[0], dy = ay - b[1], dz = az - b[2];
    return dx * dx + dy * dy + dz * dz;
}

inline bool facingOk(float px, float py, float fwdX, float fwdY, const float at[3], float minDot = 0.35f) {
    float dx = at[0] - px, dy = at[1] - py;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.05f) return true;
    dx /= len;
    dy /= len;
    return fwdX * dx + fwdY * dy >= minDot;
}

/// Returns the winning prompt id, or 0 if none.
inline uint32_t nearest(
    const std::vector<Point>& pts, float px, float py, float pz, uint32_t playerBucket, float fwdX, float fwdY, bool onFoot) {
    if (!onFoot) return 0;
    uint32_t best = 0;
    float bestD = 1e30f;
    for (const Point& p : pts) {
        if (!p.enabled || p.bucket != playerBucket) continue;
        float r = std::max(0.2f, p.radius);
        float d2 = dist2(px, py, pz, p.at);
        if (d2 > r * r) continue;
        if (!facingOk(px, py, fwdX, fwdY, p.at)) continue;
        if (d2 < bestD) {
            bestD = d2;
            best = p.id;
        }
    }
    return best;
}

}  // namespace prompts_pick