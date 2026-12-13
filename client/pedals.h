// What a car copy's engine is told to do: its driver's own pedals when they are sent (NODE_PEDALS), else a guess
// from how the car moves. Without it the game's stand-in driver has the pedals; he brakes against the speed we give
// the car, and the engine idles (and sounds like it) at full speed: measured 12-12, 16 of 17 readings.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pedals {

struct Pedals {
    float steer = 0;     // -1..1 of the car's full lock
    float throttle = 0;  // -1..1, below 0: backwards
    float brake = 0;     // 0..1
    bool hand = false;
    bool operator==(const Pedals& o) const {
        return steer == o.steer && throttle == o.throttle && brake == o.brake && hand == o.hand;
    }
};

constexpr uint64_t kFreshMs = 2500;   // sent once a second at least; older than this: guess
constexpr float kCopyBrake = 0.2f;    // the copy's speed is ours to set: more only locks its wheels and stalls the sound

inline uint8_t part(float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)); }

// i8 steering, u8 throttle, u8 brake, u8 handbrake, u8 backwards.
inline std::vector<uint8_t> pack(const Pedals& p) {
    float s = std::isfinite(p.steer) ? std::clamp(p.steer, -1.f, 1.f) : 0.f;
    float t = std::isfinite(p.throttle) ? p.throttle : 0.f, b = std::isfinite(p.brake) ? p.brake : 0.f;
    return {static_cast<uint8_t>(static_cast<int8_t>(std::lround(s * 127.f))), part(std::fabs(t)), part(b),
            static_cast<uint8_t>(p.hand ? 255 : 0), static_cast<uint8_t>(t < 0 ? 1 : 0)};
}

inline bool read(const std::vector<uint8_t>& d, Pedals& p) {
    if (d.size() < 4) return false;
    p.steer = std::max(-1.f, static_cast<int8_t>(d[0]) / 127.f);
    p.throttle = d[1] / 255.f * (d.size() > 4 && d[4] ? -1.f : 1.f);
    p.brake = d[2] / 255.f;
    p.hand = d[3] > 127;
    return true;
}

// Worth sending again: a twentieth more or less on one of them.
inline bool differs(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size() || a.size() < 5) return true;
    return std::abs(static_cast<int8_t>(a[0]) - static_cast<int8_t>(b[0])) > 6 || std::abs(a[1] - b[1]) > 12 ||
           std::abs(a[2] - b[2]) > 12 || a[3] != b[3] || a[4] != b[4];
}

// From the speed along the car's nose (m/s) and how it changes (m/s2).
inline Pedals guess(float fwd, float accel) {
    Pedals p;
    float v = std::fabs(fwd), gain = fwd < 0 ? -accel : accel;
    if (v < 0.5f && gain < 0.3f) return p;
    if (gain < -3.f) {
        p.brake = std::min(1.f, (-gain - 3.f) / 5.f + 0.2f);
        return p;
    }
    if (gain < -1.f) return p;  // off the gas
    p.throttle = std::clamp(0.25f + v * 0.01f + gain * 0.12f, 0.15f, 1.f);
    if (fwd < -0.5f) p.throttle = -p.throttle;
    return p;
}

// What is written into the copy.
inline Pedals forCopy(Pedals p, float speed) {
    if (p.throttle != 0 && std::fabs(p.throttle) > 0.05f && speed > 1.f) p.brake = 0;
    p.brake = std::min(p.brake, kCopyBrake);
    p.hand = false;
    return p;
}

}  // namespace pedals
