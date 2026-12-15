// Autoplace dev sweep: offline grid/matching/JSON helpers (autoplace_test.cpp). In-game runner in autoplace_game.h
// (included from vimp.cpp after natives are available).
#pragma once

#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace autoplace {

struct Config {
    bool dev = false;
    bool autoplace = false;
};

inline bool enabled(const Config& c) { return c.dev && c.autoplace; }

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Cell {
    float x = 0, y = 0, z = 0;
    float radius = 35.0f;
};

struct Candidate {
    std::string kind;  // "object", "door", "blip"
    Vec3 pos{};
    float heading = 0;
    uint64_t modelKey = 0;
    int blipSprite = -1;
    float sweepX = 0, sweepY = 0;
};

struct Need {
    std::string id;
    std::string area;
    std::string label;
    std::string pointKind;  // door, spawn, coords, showroom, ...
};

inline float dist2(float ax, float ay, float az, float bx, float by, float bz) {
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return dx * dx + dy * dy + dz * dz;
}

inline float areaCenterX(const std::string& area) {
    if (area == "Ambrosia") return -461.5f;
    if (area == "Port Gellhorn") return -1410.0f;
    if (area == "Leonida Keys") return -2283.9f;
    if (area == "Vice Beach") return 245.0f;
    if (area == "Vice City" || area == "Vice City suburbs") return -95.0f;
    if (area == "Grassrivers") return -900.0f;
    if (area == "Mount Kalaga") return -1200.0f;
    if (area == "Vice Bay") return 200.0f;
    if (area == "Interiors" || area == "Work routes" || area == "Vice City") return -461.5f;
    return -461.5f;
}

inline float areaCenterY(const std::string& area) {
    if (area == "Ambrosia") return 1188.3f;
    if (area == "Port Gellhorn") return -310.0f;
    if (area == "Leonida Keys") return -5936.5f;
    if (area == "Vice Beach") return -975.0f;
    if (area == "Vice City" || area == "Vice City suburbs") return 125.0f;
    if (area == "Grassrivers") return 400.0f;
    if (area == "Mount Kalaga") return 800.0f;
    if (area == "Vice Bay") return -200.0f;
    return 1188.3f;
}

inline bool wantsDoorLike(const std::string& pointKind) {
    return pointKind == "door" || pointKind == "entry" || pointKind == "exit" || pointKind == "showroom"
        || pointKind.find("door") != std::string::npos;
}

inline bool wantsSpawnLike(const std::string& pointKind) {
    return pointKind == "spawn" || pointKind == "interior_spawn" || pointKind == "testDrive"
        || pointKind == "delivery" || pointKind.find(" spawn") != std::string::npos;
}

// Default Ambrosia walk-test grid (offline tests pin exact cell count).
inline std::vector<Cell> ambrosiaGrid() {
    std::vector<Cell> cells;
    const float z = 3.0f;
    for (float x = -480.0f; x <= -400.0f; x += 40.0f) {
        for (float y = 1160.0f; y <= 1310.0f; y += 50.0f) {
            cells.push_back({x, y, z, 40.0f});
        }
    }
    return cells;
}

inline bool sameCandidate(const Candidate& a, const Candidate& b, float eps = 0.35f) {
    return a.kind == b.kind && dist2(a.pos.x, a.pos.y, a.pos.z, b.pos.x, b.pos.y, b.pos.z) <= eps * eps;
}

inline void mergeCandidate(std::vector<Candidate>& out, const Candidate& c) {
    for (const auto& e : out) {
        if (sameCandidate(e, c)) return;
    }
    out.push_back(c);
}

inline float score(const Need& need, const Candidate& cand, float maxDist2 = 250000.0f) {
    float cx = areaCenterX(need.area);
    float cy = areaCenterY(need.area);
    float dNeed = dist2(cx, cy, 3.0f, areaCenterX(need.area), areaCenterY(need.area), 3.0f);
    (void)dNeed;
    float dArea = dist2(cand.pos.x, cand.pos.y, cand.pos.z, cx, cy, 3.0f);
    if (dArea > maxDist2) return 1e30f;
    float score = std::sqrt(dArea);
    if (wantsDoorLike(need.pointKind) || wantsDoorLike(need.label)) {
        if (cand.kind == "door" || cand.kind == "object") score *= 0.55f;
        else if (cand.kind == "blip") score *= 0.85f;
        else score *= 2.5f;
    } else if (wantsSpawnLike(need.pointKind) || wantsSpawnLike(need.label)) {
        if (cand.kind == "object") score *= 0.75f;
        else score *= 1.1f;
    } else {
        if (cand.kind == "blip") score *= 0.9f;
    }
    if (need.area == "Ambrosia" && cand.sweepX != 0 && cand.sweepY != 0) {
        score *= 0.98f;
    }
    return score;
}

inline int assign(const std::vector<Need>& needs, const std::vector<Candidate>& cands,
                  std::vector<int>& outIndex) {
    outIndex.assign(needs.size(), -1);
    int matched = 0;
    std::vector<bool> used(cands.size(), false);
    for (size_t i = 0; i < needs.size(); ++i) {
        float best = 1e30f;
        int pick = -1;
        for (size_t j = 0; j < cands.size(); ++j) {
            if (used[j]) continue;
            float s = score(needs[i], cands[j]);
            if (s < best) {
                best = s;
                pick = static_cast<int>(j);
            }
        }
        if (pick >= 0 && best < 500.0f) {
            outIndex[i] = pick;
            used[static_cast<size_t>(pick)] = true;
            ++matched;
        }
    }
    return matched;
}

inline std::string escapeJson(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        o += c;
    }
    return o;
}

inline std::string candidatesToJson(const std::vector<Candidate>& cands, const char* buildNote) {
    std::ostringstream os;
    os << "{\n  \"schema_version\": 1,\n  \"source\": " << '"' << escapeJson(buildNote) << '"' << ",\n  \"candidates\": [\n";
    for (size_t i = 0; i < cands.size(); ++i) {
        const auto& c = cands[i];
        os << "    {\"kind\": \"" << escapeJson(c.kind) << "\", \"pos\": [" << c.pos.x << ", " << c.pos.y << ", " << c.pos.z
           << "], \"heading\": " << c.heading << ", \"modelKey\": \"0x";
        os.setf(std::ios::hex, std::ios::basefield);
        os.width(16);
        os.fill('0');
        os << c.modelKey;
        os.setf(std::ios::dec, std::ios::basefield);
        os << "\", \"blipSprite\": " << c.blipSprite << ", \"sweep\": [" << c.sweepX << ", " << c.sweepY << "]}";
        if (i + 1 < cands.size()) os << ',';
        os << '\n';
    }
    os << "  ]\n}\n";
    return os.str();
}

// Set by Dev menu or autoplace=1; consumed on script thread in autoplace_game.h
inline bool g_requestSweep = false;

inline void requestSweep() { g_requestSweep = true; }

}  // namespace autoplace