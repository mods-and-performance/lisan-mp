// Pure interior catalogue parser, transition state machine, door lock table, and /interior command parser.
// No ViceHook or Windows dependencies so interiors_test.cpp can test all of it offline.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace interiors {

// Wire protocol constants for reserved blob kind 27 (`proto/src/blob.rs`, `docs/PLACES.md`).
constexpr uint8_t KIND_PLACE = 27;
constexpr uint8_t PLACE_MSG_SYNC = 0;   // S->C: full places.json UTF-8
constexpr uint8_t PLACE_MSG_ENTER = 1;  // S->C: u16 len + place id
constexpr uint8_t PLACE_MSG_EXIT = 2;   // S->C: exit current interior
constexpr uint8_t PLACE_MSG_CMD = 1;    // C->S: /place cmd + probe snapshot

constexpr uint8_t PLACE_PROBE_POSE = 1 << 0;
constexpr uint8_t PLACE_PROBE_INTERIOR_ID = 1 << 1;
constexpr uint8_t PLACE_PROBE_INTERIOR_HASH = 1 << 2;
constexpr uint8_t PLACE_PROBE_INTERIOR_ORIGIN = 1 << 3;

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline float dist3(Vec3 a, Vec3 b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

struct Entry {
    std::string id;
    std::string name;
    std::vector<std::string> aliases;
    std::string kind;        // home | garage | business | store | public
    std::string confidence;  // verified | recorded_in_game | partial_recorded | unverified
    std::string interiorTemplate;  // optional template id/name ("interior")
    bool hasPrice = false;
    uint64_t price = 0;

    bool hasDoorPos = false;
    Vec3 doorPos{};
    float doorHeading = 0.0f;  // radians
    bool hasDoorHash = false;
    uint32_t doorHash = 0;
    bool hasDoorModelKey = false;
    uint64_t doorModelKey = 0;

    bool hasSpawnPos = false;
    Vec3 spawnPos{};
    float spawnHeading = 0.0f;  // radians

    bool hasExitDoorPos = false;
    Vec3 exitDoorPos{};
    float exitDoorHeading = 0.0f;  // radians

    bool hasInteriorId = false;
    int interiorId = 0;
    std::string interiorName;
    bool hasInteriorHash = false;
    uint32_t interiorHash = 0;
    bool hasInteriorOrigin = false;
    Vec3 interiorOrigin{};

    std::vector<std::string> ipls;
    std::vector<std::string> entitySets;
    std::string source;
    std::string notes;

    bool canEnter() const {
        return hasSpawnPos && std::isfinite(spawnPos.x) && std::isfinite(spawnPos.y) && std::isfinite(spawnPos.z);
    }
};

// Minimal JSON value tree for data/interiors.json (zero external dependencies).
namespace json {

struct Val {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Val> arr;
    std::vector<std::pair<std::string, Val>> obj;

    const Val* get(const char* key) const {
        if (type != Object) return nullptr;
        for (const auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

struct Parser {
    const char* p = nullptr;
    const char* end = nullptr;
    std::string err;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }

    bool fail(const char* msg) {
        if (err.empty()) err = msg;
        return false;
    }

    bool parseString(std::string& out) {
        if (p >= end || *p != '"') return fail("expected '\"'");
        ++p;
        out.clear();
        while (p < end) {
            char c = *p++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= end) return fail("unterminated escape");
                char e = *p++;
                switch (e) {
                    case '"': case '\\': case '/': out.push_back(e); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (end - p < 4) return fail("short unicode escape");
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = p[i];
                            unsigned d = 0;
                            if (h >= '0' && h <= '9') d = static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') d = static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') d = static_cast<unsigned>(h - 'A' + 10);
                            else return fail("bad unicode escape");
                            cp = (cp << 4) | d;
                        }
                        p += 4;
                        if (cp < 0x80) out.push_back(static_cast<char>(cp));
                        else out.push_back('?');
                        break;
                    }
                    default: return fail("unknown escape");
                }
            } else {
                out.push_back(c);
            }
        }
        return fail("unterminated string");
    }

    bool parseNumber(double& out) {
        const char* start = p;
        if (p < end && *p == '-') ++p;
        if (p >= end || !std::isdigit(static_cast<unsigned char>(*p))) return fail("bad number");
        while (p < end && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        if (p < end && *p == '.') {
            ++p;
            if (p >= end || !std::isdigit(static_cast<unsigned char>(*p))) return fail("bad fraction");
            while (p < end && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (p >= end || !std::isdigit(static_cast<unsigned char>(*p))) return fail("bad exponent");
            while (p < end && std::isdigit(static_cast<unsigned char>(*p))) ++p;
        }
        std::string tmp(start, static_cast<size_t>(p - start));
        char* ep = nullptr;
        out = std::strtod(tmp.c_str(), &ep);
        if (!ep || ep != tmp.c_str() + tmp.size() || !std::isfinite(out)) return fail("number out of range");
        return true;
    }

    bool parseVal(Val& out, int depth = 0) {
        if (depth > 32) return fail("nesting too deep");
        ws();
        if (p >= end) return fail("unexpected end");
        char c = *p;
        if (c == '"') {
            out.type = Val::String;
            return parseString(out.str);
        }
        if (c == '{') {
            out.type = Val::Object;
            ++p;
            ws();
            if (p < end && *p == '}') { ++p; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!parseString(k)) return false;
                ws();
                if (p >= end || *p != ':') return fail("expected ':'");
                ++p;
                Val v;
                if (!parseVal(v, depth + 1)) return false;
                out.obj.emplace_back(std::move(k), std::move(v));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == '}') { ++p; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            out.type = Val::Array;
            ++p;
            ws();
            if (p < end && *p == ']') { ++p; return true; }
            for (;;) {
                Val v;
                if (!parseVal(v, depth + 1)) return false;
                out.arr.push_back(std::move(v));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == ']') { ++p; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == 't' && end - p >= 4 && std::string(p, 4) == "true") { out.type = Val::Bool; out.b = true; p += 4; return true; }
        if (c == 'f' && end - p >= 5 && std::string(p, 5) == "false") { out.type = Val::Bool; out.b = false; p += 5; return true; }
        if (c == 'n' && end - p >= 4 && std::string(p, 4) == "null") { out.type = Val::Null; p += 4; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            out.type = Val::Number;
            return parseNumber(out.num);
        }
        return fail("unexpected token");
    }
};

inline bool parse(const std::string& text, Val& out, std::string* err = nullptr) {
    Parser ps{text.data(), text.data() + text.size(), {}};
    if (!ps.parseVal(out)) {
        if (err) *err = ps.err;
        return false;
    }
    ps.ws();
    if (ps.p != ps.end) {
        if (err) *err = "trailing characters";
        return false;
    }
    return true;
}

}  // namespace json

inline bool parseU64(const json::Val* v, uint64_t& out) {
    if (!v || v->type == json::Val::Null) return false;
    if (v->type == json::Val::Number && v->num >= 0.0) {
        out = static_cast<uint64_t>(v->num);
        return true;
    }
    if (v->type == json::Val::String && !v->str.empty()) {
        char* ep = nullptr;
        unsigned long long u = std::strtoull(v->str.c_str(), &ep, 0);
        if (ep && *ep == '\0') {
            out = static_cast<uint64_t>(u);
            return true;
        }
    }
    return false;
}

inline bool parseVec3(const json::Val* v, Vec3& out) {
    if (!v || v->type != json::Val::Array || v->arr.size() < 3) return false;
    for (int i = 0; i < 3; ++i)
        if (v->arr[i].type != json::Val::Number) return false;
    out.x = static_cast<float>(v->arr[0].num);
    out.y = static_cast<float>(v->arr[1].num);
    out.z = static_cast<float>(v->arr[2].num);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

inline void parseStringList(const json::Val* v, std::vector<std::string>& out) {
    out.clear();
    if (!v || v->type != json::Val::Array) return;
    for (const auto& item : v->arr)
        if (item.type == json::Val::String && !item.str.empty()) out.push_back(item.str);
}

struct Catalogue {
    int schemaVersion = 0;
    uint32_t gameBuild = 0;
    std::vector<Entry> entries;

    bool loadJson(const std::string& text, std::string* err = nullptr) {
        json::Val root;
        if (!json::parse(text, root, err)) return false;
        if (root.type != json::Val::Object) {
            if (err) *err = "root must be an object";
            return false;
        }
        if (const auto* sv = root.get("schema_version"); sv && sv->type == json::Val::Number)
            schemaVersion = static_cast<int>(sv->num);
        if (const auto* gb = root.get("game_build"); gb && gb->type == json::Val::Number)
            gameBuild = static_cast<uint32_t>(gb->num);
        const auto* arr = root.get("places");
        if (!arr) arr = root.get("interiors");
        if (!arr || arr->type != json::Val::Array) {
            if (err) *err = "missing 'places' or 'interiors' array";
            return false;
        }
        std::vector<Entry> parsed;
        for (const auto& item : arr->arr) {
            if (item.type != json::Val::Object) continue;
            Entry e;
            auto strField = [&](const char* k, std::string& dst) {
                if (const auto* v = item.get(k); v && v->type == json::Val::String) dst = v->str;
            };
            strField("id", e.id);
            strField("name", e.name);
            strField("kind", e.kind);
            strField("confidence", e.confidence);
            strField("interior", e.interiorTemplate);
            strField("interior_name", e.interiorName);
            strField("source", e.source);
            strField("notes", e.notes);
            if (e.id.empty() && !e.name.empty()) e.id = toLower(e.name);
            if (e.id.empty()) continue;

            uint64_t pr = 0;
            if (parseU64(item.get("price"), pr)) {
                e.hasPrice = true;
                e.price = pr;
            }

            parseStringList(item.get("aliases"), e.aliases);
            parseStringList(item.get("ipls"), e.ipls);
            parseStringList(item.get("entity_sets"), e.entitySets);

            if (const auto* door = item.get("door")) {
                if (door->type == json::Val::Array) {
                    e.hasDoorPos = parseVec3(door, e.doorPos);
                    if (door->arr.size() >= 4 && door->arr[3].type == json::Val::Number)
                        e.doorHeading = static_cast<float>(door->arr[3].num);
                } else if (door->type == json::Val::Object) {
                    e.hasDoorPos = parseVec3(door->get("pos"), e.doorPos);
                    if (const auto* h = door->get("heading"); h && h->type == json::Val::Number)
                        e.doorHeading = static_cast<float>(h->num);
                    uint64_t dh = 0;
                    if (parseU64(door->get("door_hash"), dh)) {
                        e.hasDoorHash = true;
                        e.doorHash = static_cast<uint32_t>(dh);
                    }
                    uint64_t mk = 0;
                    if (parseU64(door->get("model_key"), mk)) {
                        e.hasDoorModelKey = true;
                        e.doorModelKey = mk;
                    }
                }
            }
            const auto* sp = item.get("interior_spawn");
            if (!sp) sp = item.get("spawn");
            if (sp) {
                if (sp->type == json::Val::Array) {
                    e.hasSpawnPos = parseVec3(sp, e.spawnPos);
                    if (sp->arr.size() >= 4 && sp->arr[3].type == json::Val::Number)
                        e.spawnHeading = static_cast<float>(sp->arr[3].num);
                } else if (sp->type == json::Val::Object) {
                    e.hasSpawnPos = parseVec3(sp->get("pos"), e.spawnPos);
                    if (const auto* h = sp->get("heading"); h && h->type == json::Val::Number)
                        e.spawnHeading = static_cast<float>(h->num);
                }
            }
            if (const auto* ex = item.get("exit_door")) {
                if (ex->type == json::Val::Array) {
                    e.hasExitDoorPos = parseVec3(ex, e.exitDoorPos);
                    if (ex->arr.size() >= 4 && ex->arr[3].type == json::Val::Number)
                        e.exitDoorHeading = static_cast<float>(ex->arr[3].num);
                } else if (ex->type == json::Val::Object) {
                    e.hasExitDoorPos = parseVec3(ex->get("pos"), e.exitDoorPos);
                    if (const auto* h = ex->get("heading"); h && h->type == json::Val::Number)
                        e.exitDoorHeading = static_cast<float>(h->num);
                }
            }
            if (const auto* iid = item.get("interior_id"); iid && iid->type == json::Val::Number) {
                e.hasInteriorId = true;
                e.interiorId = static_cast<int>(iid->num);
            }
            uint64_t ih = 0;
            if (parseU64(item.get("interior_hash"), ih)) {
                e.hasInteriorHash = true;
                e.interiorHash = static_cast<uint32_t>(ih);
            }
            e.hasInteriorOrigin = parseVec3(item.get("interior_origin"), e.interiorOrigin);
            parsed.push_back(std::move(e));
        }
        entries = std::move(parsed);
        return true;
    }

    // Resolves interior template inheritance when `e.interiorTemplate` names another entry.
    Entry resolve(const Entry& e) const {
        Entry out = e;
        if (!out.interiorTemplate.empty()) {
            const Entry* tpl = find(out.interiorTemplate);
            if (tpl && tpl->id != out.id) {
                if (!out.hasSpawnPos && tpl->hasSpawnPos) {
                    out.hasSpawnPos = true;
                    out.spawnPos = tpl->spawnPos;
                    out.spawnHeading = tpl->spawnHeading;
                }
                if (!out.hasExitDoorPos && tpl->hasExitDoorPos) {
                    out.hasExitDoorPos = true;
                    out.exitDoorPos = tpl->exitDoorPos;
                    out.exitDoorHeading = tpl->exitDoorHeading;
                }
                if (!out.hasInteriorId && tpl->hasInteriorId) {
                    out.hasInteriorId = true;
                    out.interiorId = tpl->interiorId;
                }
                if (out.interiorName.empty() && !tpl->interiorName.empty()) out.interiorName = tpl->interiorName;
                if (!out.hasInteriorHash && tpl->hasInteriorHash) {
                    out.hasInteriorHash = true;
                    out.interiorHash = tpl->interiorHash;
                }
                if (!out.hasInteriorOrigin && tpl->hasInteriorOrigin) {
                    out.hasInteriorOrigin = true;
                    out.interiorOrigin = tpl->interiorOrigin;
                }
                if (out.ipls.empty()) out.ipls = tpl->ipls;
                if (out.entitySets.empty()) out.entitySets = tpl->entitySets;
            }
        }
        return out;
    }

    // Lookup by exact id, alias, display name, or unique prefix (case-insensitive).
    const Entry* find(const std::string& rawQuery) const {
        std::string q = toLower(trim(rawQuery));
        if (q.empty()) return nullptr;
        for (const auto& e : entries)
            if (toLower(e.id) == q || toLower(e.name) == q) return &e;
        for (const auto& e : entries)
            for (const auto& a : e.aliases)
                if (toLower(a) == q) return &e;
        const Entry* pref = nullptr;
        int prefHits = 0;
        for (const auto& e : entries) {
            bool hit = toLower(e.id).rfind(q, 0) == 0 || toLower(e.name).rfind(q, 0) == 0;
            for (const auto& a : e.aliases)
                if (toLower(a).rfind(q, 0) == 0) hit = true;
            if (hit) {
                pref = &e;
                ++prefHits;
            }
        }
        return prefHits == 1 ? pref : nullptr;
    }
};

// ---- Door lock book -----------------------------------------------------------------------------------------
struct DoorRecord {
    std::string key;
    bool locked = false;
    bool hasPos = false;
    Vec3 pos{};
    float closedHeading = 0.0f;
    bool hasDoorHash = false;
    uint32_t doorHash = 0;
    bool hasModelKey = false;
    uint64_t modelKey = 0;
    uint64_t updatedAt = 0;
};

struct DoorBook {
    std::map<std::string, DoorRecord> doors;

    DoorRecord& setLocked(const std::string& key, bool locked, uint64_t nowMs) {
        DoorRecord& r = doors[key];
        r.key = key;
        r.locked = locked;
        r.updatedAt = nowMs;
        return r;
    }

    bool isLocked(const std::string& key) const {
        auto it = doors.find(key);
        return it != doors.end() && it->second.locked;
    }
};

// ---- Interior enter / exit transition state machine ---------------------------------------------------------
enum class Phase {
    Idle,
    FadeOut,
    TeleportAndPin,
    WaitReady,
    FadeIn,
};

inline const char* phaseName(Phase p) {
    switch (p) {
        case Phase::Idle: return "idle";
        case Phase::FadeOut: return "fade_out";
        case Phase::TeleportAndPin: return "teleport_and_pin";
        case Phase::WaitReady: return "wait_ready";
        case Phase::FadeIn: return "fade_in";
    }
    return "?";
}

struct StepCmd {
    bool freeze = false;
    bool unfreeze = false;
    bool doTeleport = false;
    bool useLongTeleport = false;  // true when > longTeleportM (calls START_PLAYER_TELEPORT)
    Vec3 targetPos{};
    float targetHeading = 0.0f;
    bool requestStreaming = false;
    bool clearFocus = false;
    bool pinInterior = false;
    bool unpinInterior = false;
    int unpinId = 0;
    bool activateSets = false;
    bool clearRoom = false;
    bool finished = false;
    bool timedOut = false;
    uint8_t fadeAlpha = 0;  // 0..255 black overlay opacity
};

struct TransitionConfig {
    uint64_t fadeOutMs = 300;
    uint64_t fadeInMs = 300;
    uint64_t waitReadyTimeoutMs = 4000;
    uint64_t minHoldBlackMs = 200;
    float longTeleportM = 150.0f;
};

struct Transition {
    TransitionConfig cfg;
    Phase phase = Phase::Idle;
    bool exiting = false;
    bool inside = false;

    Entry activeEntry;
    bool hasSavedReturn = false;
    Vec3 savedReturnPos{};
    float savedReturnHeading = 0.0f;

    Vec3 targetPos{};
    float targetHeading = 0.0f;
    Vec3 startPos{};

    int pinnedInterior = 0;
    bool setsActivated = false;

    uint64_t startedAt = 0;
    uint64_t phaseAt = 0;
    uint64_t lastTeleportAt = 0;

    bool busy() const { return phase != Phase::Idle; }

    bool beginEnter(const Entry& entry, Vec3 currentPos, float currentHeading, uint64_t now) {
        if (!entry.canEnter()) return false;
        if (!inside) {
            savedReturnPos = currentPos;
            savedReturnHeading = currentHeading;
            hasSavedReturn = true;
        }
        activeEntry = entry;
        exiting = false;
        startPos = currentPos;
        targetPos = entry.spawnPos;
        targetHeading = entry.spawnHeading;
        setsActivated = false;
        startedAt = now;
        phaseAt = now;
        lastTeleportAt = 0;
        phase = Phase::FadeOut;
        return true;
    }

    bool beginExit(Vec3 currentPos, uint64_t now) {
        if (!inside && !hasSavedReturn) return false;
        exiting = true;
        startPos = currentPos;
        if (activeEntry.hasDoorPos) {
            targetPos = activeEntry.doorPos;
            targetHeading = activeEntry.doorHeading;
        } else if (hasSavedReturn) {
            targetPos = savedReturnPos;
            targetHeading = savedReturnHeading;
        } else {
            return false;
        }
        startedAt = now;
        phaseAt = now;
        lastTeleportAt = 0;
        phase = Phase::FadeOut;
        return true;
    }

    // Advance one frame. `observedInterior` is GET_INTERIOR_AT_COORDS(targetPos),
    // `interiorReady` is IS_INTERIOR_READY(pinnedInterior), `collisionReady` is HAS_COLLISION_LOADED_AROUND_ENTITY(me).
    StepCmd step(uint64_t now, Vec3 currentPos, int observedInterior, bool interiorReady, bool collisionReady) {
        StepCmd cmd;
        if (phase == Phase::Idle) return cmd;

        if (phase == Phase::FadeOut) {
            uint64_t dt = now >= phaseAt ? now - phaseAt : 0;
            if (cfg.fadeOutMs == 0 || dt >= cfg.fadeOutMs) {
                cmd.fadeAlpha = 255;
                phase = Phase::TeleportAndPin;
                phaseAt = now;
            } else {
                cmd.fadeAlpha = static_cast<uint8_t>((dt * 255u) / cfg.fadeOutMs);
                return cmd;
            }
        }

        if (phase == Phase::TeleportAndPin) {
            cmd.fadeAlpha = 255;
            cmd.freeze = true;
            cmd.doTeleport = true;
            cmd.targetPos = targetPos;
            cmd.targetHeading = targetHeading;
            cmd.useLongTeleport = dist3(startPos, targetPos) > cfg.longTeleportM;
            cmd.requestStreaming = true;
            lastTeleportAt = now;
            if (exiting) {
                cmd.clearRoom = true;
                if (pinnedInterior != 0) {
                    cmd.unpinInterior = true;
                    cmd.unpinId = pinnedInterior;
                    pinnedInterior = 0;
                }
            } else {
                if (pinnedInterior != 0 && observedInterior != 0 && observedInterior != pinnedInterior) {
                    cmd.unpinInterior = true;
                    cmd.unpinId = pinnedInterior;
                    pinnedInterior = 0;
                }
                if (observedInterior != 0 && pinnedInterior != observedInterior) {
                    pinnedInterior = observedInterior;
                    cmd.pinInterior = true;
                }
            }
            phase = Phase::WaitReady;
            phaseAt = now;
            return cmd;
        }

        if (phase == Phase::WaitReady) {
            cmd.fadeAlpha = 255;
            cmd.requestStreaming = true;
            cmd.targetPos = targetPos;
            cmd.targetHeading = targetHeading;

            if (!exiting && observedInterior != 0 && observedInterior != pinnedInterior) {
                if (pinnedInterior != 0) {
                    cmd.unpinInterior = true;
                    cmd.unpinId = pinnedInterior;
                }
                pinnedInterior = observedInterior;
                cmd.pinInterior = true;
            }
            if (!exiting && pinnedInterior != 0 && interiorReady && !setsActivated && !activeEntry.entitySets.empty()) {
                setsActivated = true;
                cmd.activateSets = true;
            }

            // Re-place once if still far from target after a long teleport finished or stalled.
            uint64_t waited = now >= phaseAt ? now - phaseAt : 0;
            if (dist3(currentPos, targetPos) > 4.0f && now >= lastTeleportAt + 800) {
                cmd.doTeleport = true;
                cmd.useLongTeleport = false;
                lastTeleportAt = now;
            }

            bool ready = collisionReady && (exiting || pinnedInterior == 0 || interiorReady) &&
                         dist3(currentPos, targetPos) <= 4.0f && waited >= cfg.minHoldBlackMs;
            bool timeout = waited >= cfg.waitReadyTimeoutMs;
            if (ready || timeout) {
                cmd.doTeleport = true;  // final crisp placement onto spawn/door before revealing
                cmd.useLongTeleport = false;
                cmd.clearFocus = true;
                cmd.unfreeze = true;
                cmd.timedOut = timeout && !ready;
                if (exiting) {
                    inside = false;
                    hasSavedReturn = false;
                } else {
                    inside = true;
                }
                phase = Phase::FadeIn;
                phaseAt = now;
            }
            return cmd;
        }

        if (phase == Phase::FadeIn) {
            uint64_t dt = now >= phaseAt ? now - phaseAt : 0;
            if (cfg.fadeInMs == 0 || dt >= cfg.fadeInMs) {
                cmd.fadeAlpha = 0;
                cmd.finished = true;
                phase = Phase::Idle;
            } else {
                cmd.fadeAlpha = static_cast<uint8_t>(255u - (dt * 255u) / cfg.fadeInMs);
            }
            return cmd;
        }

        return cmd;
    }
};

// ---- /interior command parser -------------------------------------------------------------------------------
enum class CmdKind {
    None,
    Help,
    List,
    Enter,
    Exit,
    Probe,
    Lock,
    Unlock,
    Reload,
};

struct ParsedCmd {
    CmdKind kind = CmdKind::None;
    std::string arg;
};

inline ParsedCmd parseCommand(const std::string& line) {
    std::string s = trim(line);
    if (s.empty()) return {};
    size_t prefixLen = 0;
    if (s.rfind("/interior", 0) == 0) prefixLen = 9;
    else if (s.rfind("interior", 0) == 0) prefixLen = 8;
    else return {};

    if (s.size() > prefixLen && !std::isspace(static_cast<unsigned char>(s[prefixLen]))) return {};
    std::string rest = trim(s.substr(prefixLen));
    if (rest.empty()) return {CmdKind::Help, {}};

    size_t sp = 0;
    while (sp < rest.size() && !std::isspace(static_cast<unsigned char>(rest[sp]))) ++sp;
    std::string sub = toLower(rest.substr(0, sp));
    std::string tail = trim(rest.substr(sp));

    if (sub == "exit" || sub == "leave" || sub == "out") return {CmdKind::Exit, tail};
    if (sub == "list" || sub == "ls") return {CmdKind::List, tail};
    if (sub == "probe" || sub == "here" || sub == "info") return {CmdKind::Probe, tail};
    if (sub == "lock") return {CmdKind::Lock, tail};
    if (sub == "unlock") return {CmdKind::Unlock, tail};
    if (sub == "reload") return {CmdKind::Reload, tail};
    if (sub == "help" || sub == "?") return {CmdKind::Help, tail};
    return {CmdKind::Enter, rest};
}

// ---- /place command detection & KIND_PLACE (27) wire codec --------------------------------------------------

inline bool isPlaceCommand(const std::string& line) {
    std::string s = toLower(trim(line));
    if (s.rfind("/place", 0) != 0) return false;
    return s.size() == 6 || std::isspace(static_cast<unsigned char>(s[6]));
}

struct ProbeSnapshot {
    bool hasPose = false;
    Vec3 pos{};
    float heading = 0.0f;
    bool hasInteriorId = false;
    int32_t interiorId = 0;
    bool hasInteriorHash = false;
    uint32_t interiorHash = 0;
    bool hasInteriorOrigin = false;
    Vec3 interiorOrigin{};
};

inline std::vector<uint8_t> encodePlaceCmd(const std::string& line, const ProbeSnapshot& snap) {
    uint8_t flags = 0;
    Vec3 pos{};
    float heading = 0.0f;
    if (snap.hasPose && std::isfinite(snap.pos.x) && std::isfinite(snap.pos.y) && std::isfinite(snap.pos.z) &&
        std::isfinite(snap.heading)) {
        flags |= PLACE_PROBE_POSE;
        pos = snap.pos;
        heading = snap.heading;
    }
    int32_t iid = 0;
    if (snap.hasInteriorId && snap.interiorId != 0) {
        flags |= PLACE_PROBE_INTERIOR_ID;
        iid = snap.interiorId;
    }
    uint32_t ihash = 0;
    if (snap.hasInteriorHash && snap.interiorHash != 0) {
        flags |= PLACE_PROBE_INTERIOR_HASH;
        ihash = snap.interiorHash;
    }
    Vec3 orig{};
    if (snap.hasInteriorOrigin && std::isfinite(snap.interiorOrigin.x) && std::isfinite(snap.interiorOrigin.y) &&
        std::isfinite(snap.interiorOrigin.z)) {
        flags |= PLACE_PROBE_INTERIOR_ORIGIN;
        orig = snap.interiorOrigin;
    }
    uint16_t len = static_cast<uint16_t>(std::min<size_t>(line.size(), 65535u));
    std::vector<uint8_t> out(40 + len, 0);
    out[0] = PLACE_MSG_CMD;
    out[1] = flags;
    auto put = [&](size_t off, const void* src, size_t n) { std::memcpy(out.data() + off, src, n); };
    put(2, &pos.x, 4);
    put(6, &pos.y, 4);
    put(10, &pos.z, 4);
    put(14, &heading, 4);
    put(18, &iid, 4);
    put(22, &ihash, 4);
    put(26, &orig.x, 4);
    put(30, &orig.y, 4);
    put(34, &orig.z, 4);
    put(38, &len, 2);
    if (len > 0) std::memcpy(out.data() + 40, line.data(), len);
    return out;
}

inline bool decodePlaceSync(const std::vector<uint8_t>& body, std::string& outJson) {
    if (body.empty() || body[0] != PLACE_MSG_SYNC) return false;
    outJson.assign(reinterpret_cast<const char*>(body.data() + 1), body.size() - 1);
    return true;
}

inline bool decodePlaceEnter(const std::vector<uint8_t>& body, std::string& outId) {
    if (body.size() < 3 || body[0] != PLACE_MSG_ENTER) return false;
    uint16_t len = static_cast<uint16_t>(body[1] | (body[2] << 8));
    if (body.size() < 3u + len) return false;
    outId.assign(reinterpret_cast<const char*>(body.data() + 3), len);
    return !outId.empty();
}

inline bool isPlaceExit(const std::vector<uint8_t>& body) {
    return !body.empty() && body[0] == PLACE_MSG_EXIT;
}

}  // namespace interiors
