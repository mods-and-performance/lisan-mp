// Targeting maths for the client scripts (scripts.cpp) and the name tags (vimp.cpp): the camera's
// projection to the screen, and a ray against an entity's box. No natives here, so scripts_test
// can check it offline.
//
// Conventions are the game's (and FiveM's): z up, heading in degrees with 0 = north (+y) and
// counter-clockwise positive, so an entity faces (-sin h, cos h); the camera's yaw and pitch in
// radians, facing (-sin yaw cos pitch, cos yaw cos pitch, sin pitch).
#pragma once
#include <cmath>

namespace target {

constexpr float kDeg = 0.01745329252f;

struct V3 {
    float x = 0, y = 0, z = 0;
};
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }

// Where the camera looks, from its yaw and pitch (radians).
inline V3 forward(float yaw, float pitch) {
    return {-std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
}

// A world point on the screen (0..1 each way, 0,0 top left), as the name tags draw them. False
// when it is behind the camera (or nearer than 0.2 m) or off the screen; sx, sy are set whenever it
// is in front, so a caller may still use them off screen.
inline bool project(V3 w, V3 cam, float yaw, float pitch, float fovDeg, float aspect, float& sx, float& sy) {
    V3 fwd = forward(yaw, pitch);
    V3 right{std::cos(yaw), std::sin(yaw), 0.f};
    V3 up = cross(right, fwd);
    V3 d = w - cam;
    float zf = dot(d, fwd);
    if (zf < 0.2f) return false;
    float th = std::tan(fovDeg * 0.5f * kDeg);
    if (!(aspect > 0.f)) aspect = 16.f / 9.f;
    float nx = dot(d, right) / (zf * th * aspect);
    float ny = dot(d, up) / (zf * th);
    sx = 0.5f + nx * 0.5f;
    sy = 0.5f - ny * 0.5f;
    return sx >= 0.f && sx <= 1.f && sy >= 0.f && sy <= 1.f;
}

// An entity as the fallback ray sees it: a box around `center`, turned by `headingDeg` about z,
// `half` its half sizes (x across, y along, z up).
struct Box {
    V3 center, half;
    float headingDeg = 0;
};

// The ray from `org` along the unit `dir`, up to `maxDist`: where it first enters the box (t, the
// distance) and the face's outward normal. A ray starting inside does not hit (it is our own).
inline bool rayBox(V3 org, V3 dir, float maxDist, const Box& b, float& t, V3& normal) {
    float h = b.headingDeg * kDeg;
    // The box's axes in the world.
    V3 ax[3] = {{std::cos(h), std::sin(h), 0.f}, {-std::sin(h), std::cos(h), 0.f}, {0.f, 0.f, 1.f}};
    float half[3] = {b.half.x, b.half.y, b.half.z};
    V3 rel = org - b.center;
    float tNear = -1e30f, tFar = 1e30f;
    int axis = -1;
    float sign = 1.f;
    for (int i = 0; i < 3; ++i) {
        float o = dot(rel, ax[i]), d = dot(dir, ax[i]);
        if (std::fabs(d) < 1e-8f) {
            if (o < -half[i] || o > half[i]) return false;
            continue;
        }
        float t1 = (-half[i] - o) / d, t2 = (half[i] - o) / d;
        float s = -1.f;  // entering through the -half face
        if (t1 > t2) {
            float k = t1;
            t1 = t2;
            t2 = k;
            s = 1.f;
        }
        if (t1 > tNear) {
            tNear = t1;
            axis = i;
            sign = s;
        }
        if (t2 < tFar) tFar = t2;
        if (tNear > tFar) return false;
    }
    if (axis < 0 || tNear < 0.f || tNear > maxDist) return false;
    t = tNear;
    normal = ax[axis] * sign;
    return true;
}

}  // namespace target
