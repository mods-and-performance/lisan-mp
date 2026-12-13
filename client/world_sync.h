#pragma once
#include <cmath>
#include <cstdint>

namespace worldsync {

// Give streaming hiccups a chance to reverse before sending a removal.
// A payment has its own confirmation (wallet change).
inline bool reportLoss(uint64_t age, unsigned misses, bool paid) {
    return paid || (age >= 1200 && misses >= 3);
}

// Watch actual displacement, not reported gait. The sender can stop moving
// at the destination while our copy is still stuck behind the counter.
struct Stall {
    uint64_t since = 0;
    float x = 0, y = 0;

    bool recover(uint64_t now, float px, float py, float error) {
        if (error < 1.5f) {
            since = 0;
            return false;
        }
        if (!since || std::hypot(px - x, py - y) > 0.35f) {
            x = px;
            y = py;
            since = now;
            return false;
        }
        if (now - since < 1250) return false;
        since = 0;
        return true;
    }
};

constexpr uint8_t kClockNode = 13;
constexpr int kDay = 86400;
inline int wrap(int seconds) { return (seconds % kDay + kDay) % kDay; }
inline int delta(int to, int from) { return wrap(to - from + kDay / 2) - kDay / 2; }
inline int seconds(int h, int m, int s) {
    if (h < 0 || h >= 24 || m < 0 || m >= 60 || s < 0 || s >= 60) return -1;
    return h * 3600 + m * 60 + s;
}

// Preserve the passage of time while following the host. Track only the
// changes we made, so leaving restores the local time even across midnight.
struct Clock {
    int adjustment = 0;
    int last = -1;
    uint64_t yieldUntil = 0;

    bool observe(int local, uint64_t now) {
        if (last >= 0 && std::abs(delta(local, last)) > 300) {
            // A story script or the player set the time. Respect the new clock.
            adjustment = 0;
            yieldUntil = now + 60000;
        }
        last = local;
        return now >= yieldUntil;
    }
    void applied(int target) {
        adjustment = delta(adjustment + delta(target, last), 0);
        last = target;
    }
    int original() const { return wrap(last - adjustment); }
};

}  // namespace worldsync
