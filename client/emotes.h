#pragma once
// Included by vimp.cpp on the game script thread.
namespace probes { inline uint32_t joaat(const char*); }
int guardedNearbyPeds(Ped me, Ped* out, int max);
namespace emotes {
constexpr uint8_t kind = 23;
// Wire codes are positions in this table: keep them stable (the server relays 0..8).
constexpr const char* names[] = {"c", "handsup", "cower", "duck", "sit", "lean", "phone", "smoke", "point"};
// Offered in the menu and to /e without dev=1. The scenario emotes are held back: in the 2026-12-14 probe sit
// and lean never reported their scenario (IS_PED_USING_SCENARIO_HASH 0) and left the same generic tasks
// (14 16 19 267) for two different names; phone and smoke make the same call. They stay in /e probe (dev=1).
constexpr bool listed[] = {true, true, true, true, false, false, false, false, true};

// The ways an emote can be started. Play uses an emote's first way; /e probe runs every way.
enum How : uint8_t { HandsUp, Cower, CowerNear, Duck, Motion, Scenario, ScenarioSeen, NearScenario, PointIk };
struct Way {
    uint8_t code;
    How how;
    const char* arg;  // a scenario or motion-state name
    int n;            // TASK_DUCK duration, or the IK part for PointIk
};
constexpr Way ways[] = {
    {1, HandsUp, nullptr, 0},
    {2, Cower, nullptr, 0},
    {2, CowerNear, nullptr, 0},                  // TASK_COWER from the nearest ped, not from nobody
    {3, Duck, nullptr, -1},
    {3, Duck, nullptr, 8000},
    {3, Motion, "MotionState_Crouch_Idle", 0},   // TASK_FORCE_MOTION_STATE: GTA V's crouch-idle state name
    {4, Scenario, "WORLD_HUMAN_SIT_GROUND", 0},
    {4, Scenario, "WORLD_HUMAN_PICNIC", 0},
    {4, NearScenario, nullptr, 0},               // whatever scenario point the game has within 4 m
    {4, ScenarioSeen, nullptr, 0},               // the scenario hash an ambient ped was seen using
    {5, Scenario, "WORLD_HUMAN_LEANING", 0},
    {6, Scenario, "WORLD_HUMAN_STAND_MOBILE", 0},
    {7, Scenario, "WORLD_HUMAN_SMOKING", 0},
    {8, PointIk, nullptr, 4},                    // SET_IK_TARGET right arm (GTA V IK_PART_ARM_RIGHT)
    {8, PointIk, nullptr, 3},                    // left arm, in case this build numbers the arms the other way
};
constexpr uint8_t kWays = static_cast<uint8_t>(std::size(ways));
// Names an ambient ped's scenario hash is matched against in the probe log.
constexpr const char* knownScenarios[] = {
    "WORLD_HUMAN_SIT_GROUND", "WORLD_HUMAN_PICNIC", "WORLD_HUMAN_LEANING", "WORLD_HUMAN_STAND_MOBILE",
    "WORLD_HUMAN_SMOKING", "WORLD_HUMAN_STAND_IMPATIENT", "WORLD_HUMAN_CLIPBOARD", "WORLD_HUMAN_DRINKING",
    "WORLD_HUMAN_AA_COFFEE", "WORLD_HUMAN_AA_SMOKE", "WORLD_HUMAN_HANG_OUT_STREET", "WORLD_HUMAN_GUARD_STAND",
    "WORLD_HUMAN_CHEERING", "WORLD_HUMAN_MOBILE_FILM_SHOCKING", "WORLD_HUMAN_TOURIST_MOBILE",
    "WORLD_HUMAN_STAND_MOBILE_UPRIGHT", "WORLD_HUMAN_SUNBATHE", "WORLD_HUMAN_SUNBATHE_BACK", "WORLD_HUMAN_BUM_SLUMPED",
    "WORLD_HUMAN_PARTYING", "WORLD_HUMAN_JOG_STANDING", "WORLD_HUMAN_MUSCLE_FLEX", "WORLD_HUMAN_SEAT_LEDGE",
    "WORLD_HUMAN_SEAT_WALL", "WORLD_HUMAN_SEAT_STEPS", "PROP_HUMAN_SEAT_BENCH", "PROP_HUMAN_SEAT_CHAIR",
    "PROP_HUMAN_SEAT_ARMCHAIR", "PROP_HUMAN_SEAT_BAR", "WORLD_HUMAN_LEANING_CASINO_TERRACE",
};

struct Action {
    uint8_t code = 0;
    uint8_t way = 0;
    Ped ped{};
    uint64_t checkAt = 0, check2At = 0, aimAt = 0;
    Vector3 point{};  // PointIk: the world position the arm reaches for
};
Action local;
std::map<uint16_t, Action> copies;
uint8_t probe = 0;  // 1 + the way /e probe runs next; 0 when off
uint64_t nextProbe = 0;
uint32_t seenScenario = 0;  // a scenario hash an ambient ped was using at probe start
Ped lastMe{};

uint8_t firstWay(uint8_t code) {
    for (uint8_t i = 0; i < kWays; ++i)
        if (ways[i].code == code) return i;
    return 0;
}
const char* scriptTask(How h) {
    switch (h) {
    case HandsUp: return "SCRIPT_TASK_HANDS_UP";
    case Cower: case CowerNear: return "SCRIPT_TASK_COWER";
    case Duck: return "SCRIPT_TASK_DUCK";
    case Motion: return "SCRIPT_TASK_FORCE_MOTION_STATE";
    case Scenario: case ScenarioSeen: return "SCRIPT_TASK_START_SCENARIO_IN_PLACE";
    case NearScenario: return "SCRIPT_TASK_USE_NEAREST_SCENARIO_TO_POS";
    default: return nullptr;
    }
}
const char* scenarioName(uint32_t h) {
    for (const char* n : knownScenarios)
        if (probes::joaat(n) == h) return n;
    return "?";
}

// ---- guarded calls (no C++ objects in these frames) ----
Ped nearestPed(Ped me) {
    Ped around[48];
    int n = guardedNearbyPeds(me, around, 48);
    Ped best{};
    float bestD = 1e9f;
    __try {
        Vector3 m = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        for (int i = 0; i < n; ++i) {
            if (!ENTITY::DOES_ENTITY_EXIST(around[i]) || ENTITY::IS_ENTITY_DEAD(around[i])) continue;
            Vector3 p = ENTITY::GET_ENTITY_COORDS(around[i], FALSE);
            float d = (p.x - m.x) * (p.x - m.x) + (p.y - m.y) * (p.y - m.y);
            if (d < bestD) bestD = d, best = around[i];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return best;
}
// Starts a way's task; false if it crashed (caught).
bool start(Ped ped, const Way& w, Ped threat) {
    __try {
        switch (w.how) {
        case HandsUp: TASK::TASK_HANDS_UP(ped, -1, Entity{}, 0, 0); break;
        case Cower: TASK::TASK_COWER(ped, -1, Entity{}, 0); break;
        case CowerNear: TASK::TASK_COWER(ped, -1, threat, 0); break;
        case Duck: TASK::TASK_DUCK(ped, w.n); break;
        case Motion: TASK::TASK_FORCE_MOTION_STATE(ped, probes::joaat(w.arg), FALSE); break;
        case Scenario:
            TASK::TASK_START_SCENARIO_IN_PLACE_HASH(ped, probes::joaat(w.arg), -1, TRUE, 0, -1.f, FALSE);
            break;
        case ScenarioSeen:
            TASK::TASK_START_SCENARIO_IN_PLACE_HASH(ped, seenScenario, -1, TRUE, 0, -1.f, FALSE);
            break;
        case NearScenario:
            TASK::TASK_USE_NEAREST_SCENARIO_TO_COORD(ped, ENTITY::GET_ENTITY_COORDS(ped, FALSE), 4.f, -1,
                                                     FALSE, FALSE, FALSE, FALSE);
            break;
        case PointIk: break;  // held frame by frame in hold()
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ik(Ped ped, int part, Vector3 at) {
    __try {
        PED::SET_IK_TARGET(ped, part, Entity{}, -1, at, 0, 200, 200);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int guardedInt(int which, Ped p, uint32_t h) {
    __try {
        switch (which) {
        case 0: return TASK::GET_SCRIPT_TASK_STATUS(p, h, FALSE);
        case 1: return IK::_INVERSE_KINEMATICS_IS_ACTIVE(p, static_cast<int>(h));
        case 2: return PED::IS_PED_USING_ANY_SCENARIO(p, FALSE);
        case 3: return TASK::_GET_SCENARIO_POINT_TYPE_PED_IS_USING(p);
        case 4: return PED::_IS_PED_COWERING(p);
        case 5: return PED::IS_PED_DUCKING(p);
        case 6: return PED::IS_PED_USING_SCENARIO_HASH(p, h);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
    return -1;
}

// Pointing: at the nearest player in front within 20 m (their head), else 5 m straight ahead at shoulder height.
Vector3 pointTarget(Ped from, uint64_t now, Action& a) {
    if (now < a.aimAt) return a.point;
    a.aimAt = now + 250;
    Vector3 f = ENTITY::GET_ENTITY_COORDS(from, FALSE);
    Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(from);
    Vector3 ahead = f;
    ahead.x += fwd.x * 5.f, ahead.y += fwd.y * 5.f, ahead.z += .45f;
    float best = 20.f * 20.f;
    auto consider = [&](Ped p) {
        if (!p.valid() || p == from || !ENTITY::DOES_ENTITY_EXIST(p) || ENTITY::IS_ENTITY_DEAD(p)) return;
        Vector3 q = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        float dx = q.x - f.x, dy = q.y - f.y, d = dx * dx + dy * dy;
        if (d < .25f || d > best) return;
        if ((dx * fwd.x + dy * fwd.y) / std::sqrt(d) < .5f) return;  // within 60 degrees of facing
        best = d;
        ahead = q;
        ahead.z += .6f;
    };
    consider(lastMe);
    for (const auto& [id, rm] : g_remotes)
        if (rm.kind == ENTITY_PLAYER && id != kMirrorId) consider(rm.ped);
    return a.point = ahead;
}

void clear(Action& a) {
    if (a.ped.valid() && ENTITY::DOES_ENTITY_EXIST(a.ped) && !ENTITY::IS_ENTITY_DEAD(a.ped)
        && !PED::IS_PED_IN_ANY_VEHICLE(a.ped, FALSE, FALSE, FALSE))
        TASK::CLEAR_PED_TASKS(a.ped, FALSE, FALSE);
    a = {};
}
void reset() {
    clear(local);
    copies.clear();
    probe = 0;
}
void check(Action& a, Ped ped, bool late) {
    const Way& w = ways[a.way];
    int status = -1, query = -1;
    if (const char* st = scriptTask(w.how)) status = guardedInt(0, ped, probes::joaat(st));
    switch (w.how) {
    case Cower: case CowerNear: query = guardedInt(4, ped, 0); break;
    case Duck: case Motion: query = guardedInt(5, ped, 0); break;
    case Scenario: query = guardedInt(6, ped, probes::joaat(w.arg)); break;
    case ScenarioSeen: query = guardedInt(6, ped, seenScenario); break;
    case NearScenario: query = guardedInt(2, ped, 0); break;
    case PointIk: query = guardedInt(1, ped, static_cast<uint32_t>(w.n)); break;
    default: break;
    }
    std::string tasks;
    for (int i = 0; i < 600; ++i)
        if (TASK::GET_IS_TASK_ACTIVE(ped, i)) tasks += " " + std::to_string(i);
    logf("emote probe: %s %s way %u (%s%s%s n=%d) %s: status=%d query=%d anyScenario=%d scenarioType=0x%08X tasks:%s",
         &a == &local ? "local" : "copy", names[a.code], a.way, scriptTask(w.how) ? scriptTask(w.how) : "SET_IK_TARGET",
         w.arg ? " " : "", w.arg ? w.arg : "", w.n, late ? "at 3.2s" : "at 1.2s", status, query,
         guardedInt(2, ped, 0), static_cast<uint32_t>(guardedInt(3, ped, 0)), tasks.c_str());
}
void play(Action& a, Ped ped, uint64_t now) {
    const Way& w = ways[a.way];
    if (a.ped != ped) {
        a.ped = ped;
        a.checkAt = now + 1200;
        a.check2At = now + 3200;
        a.aimAt = 0;
        Ped threat = w.how == CowerNear ? nearestPed(ped) : Ped{};
        bool skip = (w.how == CowerNear && !threat.valid()) || (w.how == ScenarioSeen && !seenScenario);
        if (skip) {
            if (g_cfg.dev) logf("emote probe: %s way %u skipped: %s", names[a.code], a.way,
                                w.how == CowerNear ? "no ped nearby" : "no ambient ped scenario seen");
        } else if (!start(ped, w, threat)) {
            logf("emote: %s way %u crashed (caught) starting its task", names[a.code], a.way);
        }
    }
    if (w.how == PointIk && !ik(ped, w.n, pointTarget(ped, now, a)) && a.checkAt)
        logf("emote: point way %u: SET_IK_TARGET crashed (caught)", a.way);
    if (!g_cfg.dev) return;
    if (a.checkAt && now >= a.checkAt) a.checkAt = 0, check(a, ped, false);
    if (a.check2At && now >= a.check2At) a.check2At = 0, check(a, ped, true);
}
void receive(const std::vector<uint8_t>& b) {
    if (getGameVersion() != 1794606036u || b.size() != 3 || b[2] >= std::size(names)) return;
    uint16_t id = b[0] | (b[1] << 8);
    auto it = copies.find(id);
    if (it != copies.end()) {
        auto r = g_remotes.find(id);
        if (r != g_remotes.end() && r->second.ped == it->second.ped) clear(it->second);
        copies.erase(it);
    }
    if (b[2]) {
        Action& a = copies[id];
        a.code = b[2];
        a.way = firstWay(b[2]);
    }
}
bool copy(uint16_t id, Ped ped, uint64_t now) {
    auto it = copies.find(id);
    if (it == copies.end() || ENTITY::IS_ENTITY_DEAD(ped)
        || PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) return false;
    play(it->second, ped, now);
    return true;
}
void selectAction(uint8_t code, uint8_t way) {
    clear(local);
    local.code = code;
    local.way = way;
    if (g_myId >= 0) sendBlob(kind, {code});
}
// Before the probe: what the game's own peds nearby are doing, so a scenario hash this build knows can be tried.
void scanAmbient(Ped me) {
    Ped around[48];
    int n = guardedNearbyPeds(me, around, 48), using_ = 0;
    seenScenario = 0;
    for (int i = 0; i < n; ++i) {
        if (guardedInt(2, around[i], 0) != 1) continue;
        ++using_;
        uint32_t h = static_cast<uint32_t>(guardedInt(3, around[i], 0));
        if (h && h != 0xFFFFFFFEu && h != 0xFFFFFFFFu && !seenScenario) seenScenario = h;
        if (using_ <= 8) logf("emote probe: ambient ped %d uses a scenario, type 0x%08X (%s)", i, h, scenarioName(h));
    }
    std::string tasks;
    for (int i = 0; i < 600; ++i)
        if (TASK::GET_IS_TASK_ACTIVE(me, i)) tasks += " " + std::to_string(i);
    logf("emote probe: start, %u ways; %d peds nearby, %d in a scenario; baseline tasks:%s", kWays, n, using_,
         tasks.c_str());
}
bool request(const char* name) {
    if (g_myId < 0 || getGameVersion() != 1794606036u) return false;
    if (g_cfg.dev && !_stricmp(name, "probe")) {
        probe = 1;
        nextProbe = 0;
        return true;
    }
    for (uint8_t i = 0; i < std::size(names); ++i) {
        if (!_stricmp(names[i], name) && (listed[i] || g_cfg.dev)) {
            probe = 0;
            selectAction(i, firstWay(i));
            return true;
        }
    }
    return false;
}
void step(Ped me, uint64_t now) {
    lastMe = me;
    if (!local.code && !probe) return;
    const char* why = nullptr;
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me) || ENTITY::IS_ENTITY_DEAD(me)) why = "no ped or dead";
    else if (local.ped.valid() && local.ped != me) why = "ped changed";
    else if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) why = "in a vehicle";
    else if (ENTITY::GET_ENTITY_SPEED(me) > 0.55f) why = "moving";
    else if (std::fabs(PAD::GET_CONTROL_NORMAL(0, probes::joaat("INPUT_MOVE_LR"))) > .2f
             || std::fabs(PAD::GET_CONTROL_NORMAL(0, probes::joaat("INPUT_MOVE_UD"))) > .2f) why = "move input";
    if (why) {
        if (probe) logf("emote probe: stopped during %s way %u: %s (%.2f m/s)", names[local.code], local.way, why,
                        me.valid() ? ENTITY::GET_ENTITY_SPEED(me) : 0.f);
        probe = 0;
        selectAction(0, 0);
        return;
    }
    if (probe && now >= nextProbe) {
        if (probe == 1) scanAmbient(me);
        if (probe > kWays) {
            logf("emote probe: done");
            probe = 0;
            selectAction(0, 0);
            return;
        }
        uint8_t w = probe++ - 1;
        selectAction(ways[w].code, w);
        nextProbe = now + 3500;
    }
    if (local.code) play(local, me, now);
}
} // namespace emotes
