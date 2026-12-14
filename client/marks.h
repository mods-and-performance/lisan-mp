// The marker each player sets on their map, on everyone's (docs/PROTOCOL.md, ACT_MARK). Ours goes to the server when it
// changes; the others' show on the minimap and the map. The game may not make such a marker for us (its native is not
// proven in this build): then theirs is a mark on the screen with the distance, as a robbery's place is.
//
// Included inside vimp.cpp's namespace, after chauffeur.h (its guardedMarker). In vimp.log: "mark: ...".
#pragma once

namespace marks {

struct Theirs {
    float at[3] = {};
    int blip = 0;
    bool tried = false;
    float placed[3] = {};  // where its blip was made (crew mates)
};
std::map<uint16_t, Theirs> g_theirs;
// Our crew mates (MSG_CREW, about once a second): a buddy blip each, made again when they moved.
std::map<uint16_t, Theirs> g_crew;
int g_joinedAs = -1;
bool g_on = false;  // what we last told
float g_at[3] = {};

bool guardedAdd(const float* at, int& out) {
    __try {
        // BLIP_ADD_FOR_COORDS(blip_style_buddy, where): the style mapFriendsStep's markers have.
        out = MAP::BLIP_ADD_FOR_COORDS(static_cast<Hash>(0x811F9939u), vec(at[0], at[1], at[2]));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void drop(Theirs& t) {
    if (!t.blip) return;
    int ref = t.blip;
    t.blip = 0;
    __try {
        vh::invoke<void>(0xB8555AB50D3C3625ull, reinterpret_cast<Any>(&ref));  // REMOVE_BLIP
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string nameOf(uint16_t id) {
    auto f = g_remotes.find(id);
    return f != g_remotes.end() && !f->second.name.empty() ? f->second.name : "A player";  // far off: not known here
}

void onMark(const std::vector<uint8_t>& b) {
    if (b.size() != 16) return;
    uint16_t id = static_cast<uint16_t>(b[1] | b[2] << 8);
    auto f = g_theirs.find(id);
    bool had = f != g_theirs.end();
    Theirs was = had ? f->second : Theirs{};
    if (had) drop(f->second), g_theirs.erase(f);
    if (!b[3]) return logf("mark: player %u took their marker away", id);
    Theirs t;
    std::memcpy(t.at, &b[4], 12);
    for (float v : t.at)
        if (!std::isfinite(v)) return;
    g_theirs[id] = t;
    logf("mark: player %u marked %.1f %.1f %.1f", id, t.at[0], t.at[1], t.at[2]);
    if (g_cfg.shareMarker && (!had || moved::place(was.at, t.at))) ui::notice(nameOf(id), "marked a place on the map", kit::kIce);
}

void onCrew(const std::vector<uint8_t>& b) {
    if (b.size() < 2 || b.size() != 2 + b[1] * 14u) return;
    std::map<uint16_t, Theirs> now;
    for (size_t i = 0; i < b[1]; ++i) {
        const uint8_t* p = &b[2 + i * 14];
        uint16_t id = static_cast<uint16_t>(p[0] | p[1] << 8);
        Theirs t;
        std::memcpy(t.at, p + 2, 12);
        if (!std::isfinite(t.at[0]) || !std::isfinite(t.at[1]) || !std::isfinite(t.at[2])) continue;
        auto f = g_crew.find(id);
        // Not moved far from its blip: keep the blip.
        bool keep = f != g_crew.end() && std::hypot(f->second.placed[0] - t.at[0], f->second.placed[1] - t.at[1]) < 15.0f;
        if (keep) t = f->second, std::memcpy(t.at, p + 2, 12);
        else if (f != g_crew.end()) drop(f->second);
        now[id] = t;
    }
    for (auto& [id, t] : g_crew)
        if (!now.count(id)) drop(t);
    if (now.size() != g_crew.size()) logf("mark: %zu of our crew on the map", now.size());
    g_crew = std::move(now);
}

void step(uint64_t now) {
    static uint64_t next = 0;
    if (g_joinedAs != g_myId) {  // the server has no marker of ours yet, and we have none of theirs
        g_joinedAs = g_myId;
        for (auto& [id, t] : g_theirs) drop(t);
        g_theirs.clear();
        for (auto& [id, t] : g_crew) drop(t);
        g_crew.clear();
        g_on = false;
    }
    for (auto& [id, t] : g_crew) {
        if (t.tried) continue;
        t.tried = true;
        std::memcpy(t.placed, t.at, sizeof t.placed);
        if (!guardedAdd(t.at, t.blip)) logf("mark: crew mate %u's blip CRASHED (guarded)", id);
    }
    if (g_myId < 0 || now < next) return;
    next = now + 500;
    float at[3] = {};
    bool on = g_cfg.shareMarker && chauffeur::guardedMarker(at) && std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]);
    if (on != g_on || (on && moved::any(at, g_at))) {
        g_on = on;
        std::vector<uint8_t> b(14);
        b[0] = heist::ACT_MARK, b[1] = on;
        if (on) std::memcpy(&b[2], at, 12), std::memcpy(g_at, at, sizeof g_at);
        sendBlob(11, b);
        if (on) logf("mark: ours is at %.1f %.1f %.1f: told", at[0], at[1], at[2]);
        else logf("mark: ours is gone: told");
    }
    for (auto& [id, t] : g_theirs) {
        if (!g_cfg.shareMarker) { drop(t), t.tried = false; continue; }
        if (t.tried) continue;
        t.tried = true;
        bool ok = guardedAdd(t.at, t.blip);
        logf("mark: player %u's on our map: %s (marker %d)", id, !ok ? "CRASHED (guarded)" : t.blip ? "made" : "the game made none", t.blip);
    }
}

// After heist::draw. Only those the map does not show.
void draw(Ped me) {
    if (g_myId < 0 || !me.valid()) return;
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    // Crew mates with no blip (the game made none), out of sight range: on the screen, as a marker is.
    for (auto& [id, t] : g_crew) {
        float dist = std::hypot(t.at[0] - mine.x, t.at[1] - mine.y);
        if (!t.tried || t.blip || dist < 40.0f) continue;
        Vector3 to = vec(t.at[0], t.at[1], t.at[2] + 1.6f);
        float sx = 0, sy = 0;
        int side = 0;
        if (!worldToScreen(to, sx, sy)) {
            Vector3 cam, rot;
            float fov;
            camNow(cam, rot, fov);
            side = (to.x - cam.x) * std::cos(rot.z) + (to.y - cam.y) * std::sin(rot.z) >= 0 ? 1 : -1;
        }
        kit::heistMark(sx, sy, side, nameOf(id) + "  " + kit::metres(dist), kit::kLime);
    }
    if (!g_cfg.shareMarker) return;
    for (auto& [id, t] : g_theirs) {
        float dist = std::hypot(t.at[0] - mine.x, t.at[1] - mine.y);
        if (!t.tried || t.blip || dist < 15.0f) continue;
        Vector3 to = vec(t.at[0], t.at[1], t.at[2] + 1.6f);
        float sx = 0, sy = 0;
        int side = 0;
        if (!worldToScreen(to, sx, sy)) {
            Vector3 cam, rot;
            float fov;
            camNow(cam, rot, fov);
            side = (to.x - cam.x) * std::cos(rot.z) + (to.y - cam.y) * std::sin(rot.z) >= 0 ? 1 : -1;
        }
        kit::heistMark(sx, sy, side, nameOf(id) + "  " + kit::metres(dist), kit::kIce);
    }
}

}  // namespace marks
