// Whether a map marker was moved (marks.h). No game in here: shared_stars_test.cpp.
#pragma once
#include <cmath>

namespace moved {

// Somewhere else on the map.
inline bool place(const float* a, const float* b) { return std::hypot(a[0] - b[0], a[1] - b[1]) > 1.0f; }
// That, or another floor of the same place.
inline bool any(const float* a, const float* b) { return place(a, b) || std::fabs(a[2] - b[2]) > 1.5f; }

}  // namespace moved
