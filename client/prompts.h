// Interaction points: hold to use, markers, sync from server (KIND_PROMPT 25, docs/PROMPTS.md).
// Included inside vimp.cpp after heist.h (uses kit::heistPrompt, g_enter* from no-jack, ui::g_typing).
#pragma once

#include "prompts_bridge.h"
#include "prompts_pick.h"
#include "scripts.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

namespace prompts {

constexpr uint8_t KIND_PROMPT = 25;
bool g_enterPadHeld = false;
bool g_enterKeyHeld = false;
bool g_enterPressed = false;
bool g_enterWasPad = false;

struct Entry {
    prompts_pick::Point pt;
    uint16_t holdMs = 600;
    bool marker = true;
    bool blip = false;
    bool server = false;
    std::string label;
    std::string serverEvent;
    std::string clientEvent;
    int blipId = 0;
};

std::map<uint32_t, Entry> g_pts;
uint64_t g_nextSweep = 0;
uint32_t g_nextLocal = 0x80000000u;
uint32_t g_playerBucket = 0;
uint32_t g_active = 0;
uint64_t g_holdSince = 0;
uint32_t g_devTest = 0;

static void dropBlip(Entry& e) {
    if (!e.blipId) return;
    int ref = e.blipId;
    e.blipId = 0;
    __try {
        vh::invoke<void>(0xB8555AB50D3C3625ull, reinterpret_cast<Any>(&ref));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void reset() {
    for (auto& [_, e] : g_pts) dropBlip(e);
    g_pts.clear();
    g_nextSweep = 0;
    g_active = 0;
    g_holdSince = 0;
    g_devTest = 0;
}

uint32_t add(const ::prompts_bridge::Spec& s) {
    uint32_t id = s.id ? s.id : g_nextLocal++;
    Entry e;
    e.pt.id = id;
    std::memcpy(e.pt.at, s.at, sizeof e.pt.at);
    e.pt.radius = std::max(0.2f, s.radius);
    e.pt.bucket = s.bucket;
    e.pt.enabled = true;
    e.holdMs = s.holdMs ? s.holdMs : 600;
    e.marker = s.marker;
    e.blip = s.blip;
    e.server = s.serverOwned || !s.event.empty();
    e.label = s.label.empty() ? "Interact" : s.label;
    e.serverEvent = s.event;
    e.clientEvent = s.clientEvent;
    g_nextSweep = 0;
    auto& old = g_pts[id];
    if (e.blip && old.blip && !std::memcmp(e.pt.at, old.pt.at, sizeof e.pt.at)) e.blipId = old.blipId;
    else dropBlip(old);
    g_pts[id] = std::move(e);
    return id;
}

bool remove(uint32_t id) {
    auto it = g_pts.find(id);
    if (it == g_pts.end()) return false;
    dropBlip(it->second);
    g_pts.erase(it);
    g_nextSweep = 0;
    if (g_active == id) g_active = 0;
    return true;
}

void onBlob(const std::vector<uint8_t>& b) {
    if (b.empty()) return;
    g_nextSweep = 0;
    if (b[0] == 0 && b.size() >= 7) {
        uint32_t bucket = 0;
        std::memcpy(&bucket, &b[1], 4);
        uint16_t n = static_cast<uint16_t>(b[5] | (b[6] << 8));
        g_playerBucket = bucket;
        std::vector<uint32_t> keep;
        const uint8_t* p = &b[7];
        size_t left = b.size() - 7;
        for (uint16_t i = 0; i < n && left >= 27; ++i) {
            ::prompts_bridge::Spec s;
            s.id = 0;
            std::memcpy(&s.id, p, 4);
            std::memcpy(s.at, p + 4, 12);
            std::memcpy(&s.radius, p + 16, 4);
            std::memcpy(&s.bucket, p + 20, 4);
            uint16_t hold = static_cast<uint16_t>(p[24] | (p[25] << 8));
            uint8_t flags = p[26];
            p += 27;
            left -= 27;
            auto takeStr = [&](std::string& out) -> bool {
                if (left < 2) return false;
                uint16_t len = static_cast<uint16_t>(p[0] | (p[1] << 8));
                if (left < 2u + len) return false;
                out.assign(reinterpret_cast<const char*>(p + 2), len);
                p += 2 + len;
                left -= 2 + len;
                return true;
            };
            std::string label, ev;
            if (!takeStr(label) || !takeStr(ev)) break;
            s.holdMs = hold ? hold : 600;
            s.marker = (flags & 1) != 0;
            s.blip = (flags & 2) != 0;
            s.serverOwned = true;
            s.label = label;
            s.event = ev;
            keep.push_back(s.id);
            add(s);
        }
        for (auto it = g_pts.begin(); it != g_pts.end();) {
            if (it->second.server && std::find(keep.begin(), keep.end(), it->first) == keep.end()) {
                dropBlip(it->second);
                it = g_pts.erase(it);
            } else {
                ++it;
            }
        }
        return;
    }
}

bool guardedDrawMarker(float x, float y, float z) {
    __try {
        // DRAW_MARKER: ring on the ground (type 2 in GTA V; best-effort on VI).
        vh::invoke<void>(0x28477EC23D892089ull, 2, vec(x, y, z - 0.95f), vec(0, 0, 0), vec(0, 0, 0), vec(0.8f, 0.8f, 0.25f), 120, 200, 80, 140,
                         FALSE, FALSE, 2, FALSE, nullptr, nullptr, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void drawMarkerFallback(float sx, float sy) {
    drawRect(sx - 0.012f, sy - 0.004f, 0.024f, 0.008f, 0x78C85088u);
    drawRect(sx - 0.003f, sy - 0.012f, 0.006f, 0.016f, 0x78C850CCu);
}

void ensureBlip(Entry& e) {
    if (!e.blip || e.blipId) return;
    __try {
        int b = MAP::BLIP_ADD_FOR_COORDS(static_cast<Hash>(0x811F9939u), vec(e.pt.at[0], e.pt.at[1], e.pt.at[2]));
        if (b) e.blipId = b;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void complete(uint32_t id, Entry& e) {
    logf("prompt: used id %u (%s)", id, e.label.c_str());
    if (e.server && !e.serverEvent.empty() && g_myId >= 0) {
        std::vector<uint8_t> body = {1};
        body.resize(5);
        std::memcpy(body.data() + 1, &id, 4);
        sendBlob(KIND_PROMPT, body);
    }
    if (!e.clientEvent.empty()) scripts::dispatchLocal(e.clientEvent, id);
    g_active = 0;
    g_holdSince = 0;
}

bool command(const std::string& line) {
    if (!g_cfg.dev) return false;
    if (line != "/prompttest" && line != "prompttest") return false;
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid()) return true;
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (g_devTest) remove(g_devTest);
    ::prompts_bridge::Spec s;
    s.at[0] = at.x;
    s.at[1] = at.y;
    s.at[2] = at.z;
    s.radius = 2.f;
    s.bucket = g_playerBucket;
    s.holdMs = 600;
    s.marker = true;
    s.blip = false;
    s.label = "Dev prompt test";
    s.clientEvent = "prompts:devTest";
    g_devTest = add(s);
    kit::chatLine("prompt", "Hold Triangle or E at your feet (prompttest)", kit::kLime);
    return true;
}

void step(Ped me, uint64_t now) {
    if (!me.valid() || g_myId < 0 || ui::g_typing || ui::g_menuOpen) {
        g_active = 0;
        g_holdSince = 0;
        return;
    }
    static std::vector<prompts_pick::Point> pick;
    static float origin[3]{};
    if (g_pts.empty()) { g_active = 0; g_holdSince = 0; return; }
    if (pick.empty() && now < g_nextSweep) return;
    Vector3 pos = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (now >= g_nextSweep || prompts_pick::dist2(pos.x, pos.y, pos.z, origin) > 400.f) {
        g_nextSweep = now + 500;
        origin[0] = pos.x; origin[1] = pos.y; origin[2] = pos.z;
        pick.clear();
        for (auto& [id, e] : g_pts) {
            ensureBlip(e);
            if (e.pt.bucket != g_playerBucket) continue;
            float range = std::max(60.f, e.pt.radius) + 20.f;
            if (prompts_pick::dist2(pos.x, pos.y, pos.z, e.pt.at) <= range * range) pick.push_back(e.pt);
        }
        // Bound dense areas. Re-rank sooner when walking through a cluster.
        if (pick.size() > 64) {
            auto distance = [&](const auto& p) { return prompts_pick::dist2(pos.x, pos.y, pos.z, p.at); };
            std::partial_sort(pick.begin(), pick.begin() + 64, pick.end(), [&](const auto& a, const auto& b) {
                return distance(a) < distance(b);
            });
            pick.resize(64);
            g_nextSweep = now + 100;
        }
    }
    if (pick.empty()) { g_active = 0; g_holdSince = 0; return; }
    bool onFoot = !PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
    Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(me);
    for (const auto& point : pick) {
        auto& e = g_pts.at(point.id);
        if (e.marker && prompts_pick::dist2(pos.x, pos.y, pos.z, point.at) <= 3600.f) {
            if (!guardedDrawMarker(e.pt.at[0], e.pt.at[1], e.pt.at[2])) {
                float sx = 0, sy = 0;
                if (worldToScreen(vec(e.pt.at[0], e.pt.at[1], e.pt.at[2] + 0.2f), sx, sy)) drawMarkerFallback(sx, sy);
            }
        }
    }
    uint32_t want = prompts_pick::nearest(pick, pos.x, pos.y, pos.z, g_playerBucket, fwd.x, fwd.y, onFoot);
    if (want != g_active) {
        g_active = want;
        g_holdSince = 0;
    }
    if (!g_active) return;
    Entry& e = g_pts[g_active];
    bool pad = prompts::g_enterPadHeld || (prompts::g_enterPressed && prompts::g_enterWasPad);
    bool key = prompts::g_enterKeyHeld || (prompts::g_enterPressed && !prompts::g_enterWasPad);
    bool holding = pad || key;
    if (holding) {
        if (!g_holdSince) g_holdSince = now;
        blockGameInput(VH_BLOCK_PAD_ENTER);
        float t = static_cast<float>(now - g_holdSince) / static_cast<float>(std::max<uint16_t>(e.holdMs, 50));
        float prog = std::min(1.f, t);
        const char* keyLabel = pad ? "HOLD TRIANGLE" : "HOLD E";
        kit::heistPrompt(0, keyLabel, e.label, prog, kit::kLime);
        if (prog >= 1.f) complete(g_active, e);
    } else {
        g_holdSince = 0;
        const char* keyLabel = prompts::g_enterWasPad ? "TRIANGLE" : "E";
        kit::heistPrompt(0, keyLabel, e.label, 0, kit::kLime);
    }
}

}  // namespace prompts