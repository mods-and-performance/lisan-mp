// In-game autoplace sweep (dev=1, autoplace=1 or Dev menu). Included from vimp.cpp only.
#pragma once

#include "autoplace.h"

#include <fstream>

namespace autoplace {

inline bool sehBlipCoords(int blip, Vector3* out, DWORD* ex) {
    __try {
        *out = HUD::GET_BLIP_COORDS(blip);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (ex) *ex = GetExceptionCode();
        return false;
    }
}

inline void collectBlips(Vector3 center, float radius, float sweepX, float sweepY, std::vector<Candidate>& out) {
    float r2 = radius * radius;
    for (int i = 0; i < 8192; ++i) {
        if (!HUD::DOES_BLIP_EXIST(i)) continue;
        Vector3 p{};
        DWORD ex = 0;
        if (!sehBlipCoords(i, &p, &ex)) continue;
        float dx = p.x - center.x, dy = p.y - center.y, dz = p.z - center.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        Candidate c;
        c.kind = "blip";
        c.pos = {p.x, p.y, p.z};
        c.blipSprite = i;
        c.sweepX = sweepX;
        c.sweepY = sweepY;
        mergeCandidate(out, c);
    }
}

inline void collectObjects(Vector3 center, float radius, float sweepX, float sweepY, std::vector<Candidate>& out) {
    float r2 = radius * radius;
    for (uintptr_t e : poolEntries(4, 16384)) {
        uint64_t q = 0;
        Vector3 p{};
        if (!readU64(e + 0x38, q) || q < 65536 || !readF32(q + 0x90, p.x) || !readF32(q + 0x94, p.y) || !readF32(q + 0x98, p.z)) continue;
        float dx = p.x - center.x, dy = p.y - center.y, dz = p.z - center.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        uint64_t k = poolModelKey(e);
        if (!k) continue;
        Candidate c;
        c.kind = "object";
        c.pos = {p.x, p.y, p.z};
        c.modelKey = k;
        c.sweepX = sweepX;
        c.sweepY = sweepY;
        DWORD ex = 0;
        Entity obj{};
        if (interiors_rt::sehClosestObjectOfType(p, 0.5f, k, &obj, &ex) && obj.valid()) {
            c.heading = ENTITY::GET_ENTITY_HEADING(obj);
            float dx2 = p.x - center.x, dy2 = p.y - center.y;
            if (dx2 * dx2 + dy2 * dy2 < 9.0f) c.kind = "door";
        }
        mergeCandidate(out, c);
    }
}

enum class SweepPhase { Idle, Teleport, Wait, Scan, Write };

struct Runner {
    bool running = false;
    size_t cell = 0;
    uint64_t phaseUntil = 0;
    std::vector<Cell> grid;
    std::vector<Candidate> found;
    SweepPhase phase = SweepPhase::Idle;
};

inline Runner& runner() {
    static Runner r;
    return r;
}

inline void beginSweep(Ped me) {
    auto& r = runner();
    if (r.running) return;
    r = Runner{};
    r.grid = ambrosiaGrid();
    r.running = !r.grid.empty();
    r.phase = SweepPhase::Teleport;
    r.cell = 0;
  if (r.running) {
        logf("autoplace: sweep starting (%zu cells)", r.grid.size());
        ui::notice("Autoplace", "Sweep started — watch vimp.log", kit::kIce);
    }
    (void)me;
}

inline void writeCandidates() {
    auto& r = runner();
    std::string path = g_dir + "autoplace_candidates.json";
    std::string json = candidatesToJson(r.found, "client autoplace sweep");
    std::ofstream out(path, std::ios::trunc);
    out << json;
    out.close();
    logf("autoplace: wrote %zu candidates to %s", r.found.size(), path.c_str());
    ui::notice("Autoplace", std::to_string(r.found.size()) + " candidates written", kit::kSun);
}

inline void step(Ped me, uint64_t now) {
    if (!enabled({g_cfg.dev, g_cfg.autoplace}) && !runner().running) return;
    if (g_requestSweep && me.valid()) {
        g_requestSweep = false;
        beginSweep(me);
    }
    auto& r = runner();
    if (!r.running || !me.valid()) return;
    if (now < r.phaseUntil) return;

    if (r.cell >= r.grid.size()) {
        writeCandidates();
        r.running = false;
        r.phase = SweepPhase::Idle;
        return;
    }

    const Cell& c = r.grid[r.cell];
    switch (r.phase) {
        case SweepPhase::Teleport: {
            Vector3 to = vec(c.x, c.y, c.z + 0.5f);
            PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), to, 0.0f, TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
            r.phase = SweepPhase::Wait;
            r.phaseUntil = now + 2200;
            break;
        }
        case SweepPhase::Wait:
            r.phase = SweepPhase::Scan;
            r.phaseUntil = now + 400;
            break;
        case SweepPhase::Scan: {
            Vector3 center = vec(c.x, c.y, c.z);
            collectObjects(center, c.radius, c.x, c.y, r.found);
            collectBlips(center, c.radius + 80.0f, c.x, c.y, r.found);
            logf("autoplace: cell %.0f,%.0f -> %zu total", c.x, c.y, r.found.size());
            ++r.cell;
            r.phase = SweepPhase::Teleport;
            r.phaseUntil = now + 200;
            break;
        }
        default:
            break;
    }
}

}  // namespace autoplace