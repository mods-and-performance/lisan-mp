// Developer pillar probes: test unproven GTA VI natives in one run of the game, safest to riskiest.
//
// Off by default: runs only with dev=1 AND pillar_probes=1 (and probe 6 only with pillar_probes_model=1).
// Started and stopped on purpose in game with F12, only while on foot and with no other players connected.
//
// The gating, step ordering, timeout, cleanup tracking and joaat hash live in namespace probes with no game
// dependencies (tested offline by probes_test.cpp). When included by vimp.cpp (after natives.h / clothes.h,
// where VH_API is defined), the SEH native helpers and in-game runner are compiled too.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace probes {

// ---- gating and configuration ------------------------------------------------------------------
struct Config {
    bool dev = false;           // dev=1 (or VIMP_DEV=1)
    bool pillarProbes = false;  // pillar_probes=1 (or VIMP_PILLAR_PROBES=1)
    bool modelProbe = false;    // pillar_probes_model=1 (or VIMP_PILLAR_PROBES_MODEL=1)
};

inline bool enabled(const Config& c) { return c.dev && c.pillarProbes; }
inline bool modelEnabled(const Config& c) { return enabled(c) && c.modelProbe; }

struct StartContext {
    bool onFoot = false;
    bool alive = true;
    int otherPlayers = 0;  // remote ENTITY_PLAYER count (bots included, local mirror excluded)
};

enum class GateResult { Allow, Disabled, OtherPlayers, NotOnFoot, Dead };

inline GateResult canStart(const Config& c, const StartContext& ctx) {
    if (!enabled(c)) return GateResult::Disabled;
    if (ctx.otherPlayers > 0) return GateResult::OtherPlayers;
    if (!ctx.onFoot) return GateResult::NotOnFoot;
    if (!ctx.alive) return GateResult::Dead;
    return GateResult::Allow;
}

inline const char* gateReason(GateResult r) {
    switch (r) {
        case GateResult::Allow: return "allowed";
        case GateResult::Disabled: return "disabled (requires dev=1 and pillar_probes=1)";
        case GateResult::OtherPlayers: return "other players connected (bots included)";
        case GateResult::NotOnFoot: return "player must be on foot";
        case GateResult::Dead: return "player must be alive";
    }
    return "unknown";
}

// Lowercase Jenkins one-at-a-time hash, identical to client/scripts.cpp and vicehook/menu/menu.cpp.
inline uint32_t joaat(const char* s) {
    if (!s) return 0;
    uint32_t h = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 32);
        h += c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// ---- step table (ordered safest -> riskiest) ---------------------------------------------------
enum class StepId : int {
    Witnesses = 0,
    HandsUp = 1,
    Trunk = 2,
    Scenario = 3,
    PropAttach = 4,
    PlayerModel = 5,
    Count = 6
};

constexpr int kStepCount = static_cast<int>(StepId::Count);

struct StepSpec {
    StepId id;
    const char* name;
    uint64_t timeoutMs;
};

constexpr StepSpec kSteps[kStepCount] = {
    {StepId::Witnesses, "witnesses", 3000},
    {StepId::HandsUp, "hands_up", 6000},
    {StepId::Trunk, "trunk", 25000},
    {StepId::Scenario, "scenario", 12000},
    {StepId::PropAttach, "prop_attach", 10000},
    {StepId::PlayerModel, "player_model", 15000},
};

enum class Outcome { Pending, Ok, Failed, CrashedCaught, Skipped };

inline const char* outcomeName(Outcome o) {
    switch (o) {
        case Outcome::Pending: return "pending";
        case Outcome::Ok: return "ok";
        case Outcome::Failed: return "failed";
        case Outcome::CrashedCaught: return "crashed-caught";
        case Outcome::Skipped: return "skipped";
    }
    return "unknown";
}

struct StepResult {
    Outcome outcome = Outcome::Pending;
    std::string details;
};

// Tracks what the probe created or changed so timeouts, stop-in-the-middle and normal completion
// always clean up everything.
struct Resources {
    bool spawnedCar = false;
    bool carDoorOpened = false;
    bool tasksIssued = false;
    bool spawnedProp = false;
    bool propAttached = false;
    bool modelSwapped = false;
    bool outfitPending = false;

    bool any() const {
        return spawnedCar || carDoorOpened || tasksIssued || spawnedProp || propAttached || modelSwapped || outfitPending;
    }
};

// Pure state machine driving step order, timeouts, model gating, logging and cleanup.
struct Runner {
    Config cfg;
    bool running = false;
    bool finished = false;
    bool stoppedByUser = false;
    bool stepLogged = false;
    int cur = -1;
    uint64_t stepStartedAt = 0;
    uint64_t runStartedAt = 0;
    uint64_t finishedAt = 0;
    int cleanupsRun = 0;
    Resources res;
    StepResult results[kStepCount];
    std::string liveDetail;
    std::string lastNotice;
    uint64_t lastNoticeAt = 0;

    void resetResults() {
        for (int i = 0; i < kStepCount; ++i) results[i] = StepResult{};
    }

    GateResult start(const StartContext& ctx, uint64_t now) {
        GateResult g = canStart(cfg, ctx);
        if (g != GateResult::Allow) {
            lastNotice = std::string("Refused: ") + gateReason(g);
            lastNoticeAt = now;
            return g;
        }
        running = true;
        finished = false;
        stoppedByUser = false;
        stepLogged = false;
        cur = 0;
        stepStartedAt = now;
        runStartedAt = now;
        finishedAt = 0;
        res = Resources{};
        resetResults();
        liveDetail.clear();
        lastNotice.clear();
        return GateResult::Allow;
    }

    uint64_t stepElapsed(uint64_t now) const {
        return (running && now >= stepStartedAt) ? (now - stepStartedAt) : 0;
    }

    bool isTimedOut(uint64_t now) const {
        if (!running || cur < 0 || cur >= kStepCount) return false;
        return stepElapsed(now) >= kSteps[cur].timeoutMs;
    }

    std::string summaryLine() const {
        int nOk = 0, nFail = 0, nCrash = 0, nSkip = 0;
        std::string perStep;
        for (int i = 0; i < kStepCount; ++i) {
            switch (results[i].outcome) {
                case Outcome::Ok: ++nOk; break;
                case Outcome::Failed: ++nFail; break;
                case Outcome::CrashedCaught: ++nCrash; break;
                case Outcome::Skipped: ++nSkip; break;
                case Outcome::Pending: break;
            }
            if (!perStep.empty()) perStep += " ";
            perStep += std::string(kSteps[i].name) + "=" + outcomeName(results[i].outcome);
        }
        char buf[192];
        std::snprintf(buf, sizeof buf, "probe: summary ok=%d failed=%d crashed=%d skipped=%d stopped=%d | ",
                      nOk, nFail, nCrash, nSkip, stoppedByUser ? 1 : 0);
        return std::string(buf) + perStep;
    }

    template <class CleanupFn, class LogFn>
    bool stop(uint64_t now, CleanupFn&& cleanupFn, LogFn&& logFn) {
        if (!running) return false;
        stoppedByUser = true;
        if (cur >= 0 && cur < kStepCount) {
            if (results[cur].outcome == Outcome::Pending) {
                results[cur] = {Outcome::Skipped, "stopped by user"};
                logFn(std::string("probe: ") + kSteps[cur].name + ": skipped stopped by user");
            }
            for (int i = cur + 1; i < kStepCount; ++i) {
                if (results[i].outcome == Outcome::Pending) {
                    results[i] = {Outcome::Skipped, "stopped by user"};
                    logFn(std::string("probe: ") + kSteps[i].name + ": skipped stopped by user");
                }
            }
        }
        cleanupFn(res);
        res = Resources{};
        ++cleanupsRun;
        running = false;
        finished = true;
        finishedAt = now;
        stepLogged = false;
        liveDetail = "Stopped by user (restored)";
        logFn(summaryLine());
        return true;
    }

    template <class StepFn, class CleanupFn, class LogFn>
    void tick(uint64_t now, StepFn&& stepFn, CleanupFn&& cleanupFn, LogFn&& logFn) {
        if (!running) return;
        if (cur < 0 || cur >= kStepCount) {
            cleanupFn(res);
            res = Resources{};
            ++cleanupsRun;
            running = false;
            finished = true;
            finishedAt = now;
            logFn(summaryLine());
            return;
        }

        const StepSpec& spec = kSteps[cur];

        // Probe 6 is gated behind pillar_probes_model=1 (default 0).
        if (spec.id == StepId::PlayerModel && !modelEnabled(cfg)) {
            results[cur] = {Outcome::Skipped, "pillar_probes_model=0"};
            logFn("probe: player_model: skipped pillar_probes_model=0 (set pillar_probes_model=1 to enable)");
            advance(now, cleanupFn, logFn, false);
            return;
        }

        if (!stepLogged) {
            stepLogged = true;
            stepStartedAt = now;
            logFn(std::string("probe: ") + spec.name + ": start");
        }

        if (isTimedOut(now)) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "timeout after %llu ms",
                          static_cast<unsigned long long>(spec.timeoutMs));
            results[cur] = {Outcome::Failed, buf};
            logFn(std::string("probe: ") + spec.name + ": failed " + buf);
            cleanupFn(res);
            res = Resources{};
            ++cleanupsRun;
            advance(now, cleanupFn, logFn, false);
            return;
        }

        StepResult r = stepFn(spec.id, now, stepElapsed(now), res);
        if (r.outcome != Outcome::Pending) {
            results[cur] = r;
            std::string line = std::string("probe: ") + spec.name + ": " + outcomeName(r.outcome);
            if (!r.details.empty()) line += " " + r.details;
            logFn(line);
            bool needCleanup = res.any();
            advance(now, cleanupFn, logFn, needCleanup);
        }
    }

private:
    template <class CleanupFn, class LogFn>
    void advance(uint64_t now, CleanupFn&& cleanupFn, LogFn&& logFn, bool cleanupNow) {
        if (cleanupNow) {
            cleanupFn(res);
            res = Resources{};
            ++cleanupsRun;
        }
        ++cur;
        stepStartedAt = now;
        stepLogged = false;
        liveDetail.clear();
        if (cur >= kStepCount) {
            cleanupFn(res);
            res = Resources{};
            ++cleanupsRun;
            running = false;
            finished = true;
            finishedAt = now;
            logFn(summaryLine());
        }
    }
};

#ifdef VH_API
// ---- in-game SEH helpers (POD only: __try cannot share a function with C++ objects, C2712) -----
constexpr int kToggleKey = VK_F12;
constexpr const char* kToggleKeyName = "F12";

// Known-good repo model keys (never invented):
// - Ped: a_m_m_aa_bigshot_beachpop_mixed_high_00 (client/vimp.cpp, client/vimp.ini.example, bot/src/main.rs)
// - Alt ped (if already using the first): protagonist key from vicehook/docs/SPAWNING.md & selftest.cpp
// - Prop object: proven with VI_CREATE_OBJECT_ASYNC in vicehook/docs/SPAWNING.md:114
// - Right hand bone: joaat("skel_r_hand"), proven in client/vimp.cpp:2918
constexpr uint64_t kRepoPedModel = 0x32EDCFD0174003E8ull;
constexpr uint64_t kAltPedModel = 0x6B13B6B43F959856ull;
constexpr uint64_t kRepoPropModel = 0x69A90EE1885248A2ull;
constexpr uint32_t kRightHandBoneHash = 0xB35ABA83u;

struct PlayerSnapshot {
    Ped ped;
    uint64_t model = 0;
    int health = 0;
    int maxHealth = 0;
    uint64_t weapon = 0;
    BOOL armed = FALSE;
    BOOL gpCamRendering = FALSE;
    Vector3 gpCam{};
    Vector3 finalCam{};
};

inline bool sehWitnessesActive(Entity me, BOOL* out, DWORD* code) {
    __try {
        *out = LAW::ARE_WITNESSES_ACTIVE(me);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehTaskHandsUp(Entity me, int durationMs, DWORD* code) {
    __try {
        TASK::TASK_HANDS_UP(me, durationMs, Entity{}, 0, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehClearPedTasks(Entity me, BOOL immediate, DWORD* code) {
    __try {
        if (immediate) TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
        else TASK::CLEAR_PED_TASKS(me, FALSE, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehGetPlayersLastVehicle(Vehicle* out, DWORD* code) {
    __try {
        *out = PLAYER::GET_PLAYERS_LAST_VEHICLE();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehGetNumDoors(Vehicle v, int* out, DWORD* code) {
    __try {
        *out = VEHICLE::GET_NUMBER_OF_VEHICLE_DOORS(v);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehSetDoorOpen(Vehicle v, int idx, BOOL loose, BOOL instant, DWORD* code) {
    __try {
        VEHICLE::SET_VEHICLE_DOOR_OPEN(v, idx, loose, instant);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehSetDoorShut(Vehicle v, int idx, BOOL instant, DWORD* code) {
    __try {
        VEHICLE::SET_VEHICLE_DOOR_SHUT(v, idx, instant);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehIsDoorFullyOpen(Vehicle v, int idx, BOOL* out, DWORD* code) {
    __try {
        *out = VEHICLE::IS_VEHICLE_DOOR_FULLY_OPEN(v, idx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehDeleteVehicle(Vehicle v, DWORD* code) {
    __try {
        if (ENTITY::DOES_ENTITY_EXIST(v)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
            Vehicle ref = v;
            vh::invoke<void>(0x73B58F071DF56F62ull, reinterpret_cast<Any>(&ref));  // DELETE_VEHICLE
            if (ENTITY::DOES_ENTITY_EXIST(v)) {
                ref = v;
                ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehStartScenarioHash(Entity me, uint32_t hash, int durationMs, BOOL playEnter,
                                 uint32_t condHash, float heading, BOOL sitting, DWORD* code) {
    __try {
        TASK::TASK_START_SCENARIO_IN_PLACE_HASH(me, static_cast<Hash>(hash), durationMs, playEnter,
                                                static_cast<Hash>(condHash), heading, sitting);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehScenarioQuery(Entity me, uint32_t hash, BOOL* usingAny, BOOL* usingHash,
                             BOOL* active, DWORD* code) {
    __try {
        *usingAny = nativeExists(0x7F07AEBCA854B5CFull) ? PED::IS_PED_USING_ANY_SCENARIO(me, FALSE) : -1;
        *usingHash = nativeExists(0xA837DD93CB2953EEull) ? PED::IS_PED_USING_SCENARIO_HASH(me, static_cast<Hash>(hash)) : -1;
        *active = nativeExists(0x7D37D33C55ECA06Bull) ? TASK::IS_PED_ACTIVE_IN_SCENARIO(me, FALSE) : -1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehGetBoneIndexByName(Entity e, uint32_t boneHash, int* out, DWORD* code) {
    __try {
        *out = ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME(e, static_cast<int>(boneHash));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehAttachEntity(Entity child, Entity parent, int boneIdx, Vector3 pos, Vector3 rot,
                            BOOL p5, BOOL p6, BOOL p7, BOOL p8, int p9, DWORD* code) {
    __try {
        ENTITY::ATTACH_ENTITY_TO_ENTITY(child, parent, boneIdx, pos, rot, p5, p6, p7, p8, p9);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehIsEntityAttached(Entity child, Entity parent, BOOL* attached,
                                BOOL* attachedToParent, DWORD* code) {
    __try {
        *attached = ENTITY::IS_ENTITY_ATTACHED(child);
        *attachedToParent = nativeExists(0x6B68FAC1EAB5C3ADull)
                                ? ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY(child, parent)
                                : -1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehDetachEntity(Entity e, BOOL p1, BOOL p2, DWORD* code) {
    __try {
        ENTITY::DETACH_ENTITY(e, p1, p2);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehDeleteObject(Object obj, DWORD* code) {
    __try {
        if (ENTITY::DOES_ENTITY_EXIST(obj)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(obj, TRUE, TRUE);
            Object ref = obj;
            OBJECT::DELETE_OBJECT(reinterpret_cast<Any>(&ref));
            if (ENTITY::DOES_ENTITY_EXIST(obj)) {
                ref = obj;
                ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

// 64-bit model helpers: bypass natives.h's 32-bit Hash wrappers so full 64-bit keys pass intact.
inline bool sehModelInfo(uint64_t model64, BOOL* valid, BOOL* inCd, BOOL* isPed,
                         BOOL* loaded, DWORD* code) {
    __try {
        *valid = nativeExists(0xF848F103C6D37271ull) ? vh::invoke<BOOL>(0xF848F103C6D37271ull, model64) : -1;
        *inCd = nativeExists(0x8E930071290C4928ull) ? vh::invoke<BOOL>(0x8E930071290C4928ull, model64) : -1;
        *isPed = nativeExists(0x292E82253C0F6216ull) ? vh::invoke<BOOL>(0x292E82253C0F6216ull, model64) : -1;
        *loaded = nativeExists(0x622A2E49ED7C4747ull) ? vh::invoke<BOOL>(0x622A2E49ED7C4747ull, model64) : -1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehRequestModel64(uint64_t model64, BOOL p1, DWORD* code) {
    __try {
        vh::invoke<void>(0x9DB903CF05D701C5ull, model64, p1);  // REQUEST_MODEL
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehHasModelLoaded64(uint64_t model64, BOOL* loaded, DWORD* code) {
    __try {
        *loaded = vh::invoke<BOOL>(0x622A2E49ED7C4747ull, model64);  // HAS_MODEL_LOADED
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehReleaseModel64(uint64_t model64, DWORD* code) {
    __try {
        if (nativeExists(0xD742B065B5269106ull))
            vh::invoke<void>(0xD742B065B5269106ull, model64);  // SET_MODEL_AS_NO_LONGER_NEEDED
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehSetPlayerModel64(int playerIdx, uint64_t model64, BOOL p2, DWORD* code) {
    __try {
        vh::invoke<void>(0x895CEAF912BFC7FFull, playerIdx, model64, p2);  // SET_PLAYER_MODEL
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

inline bool sehPlayerSnapshot(PlayerSnapshot* out, DWORD* code) {
    __try {
        Ped me = PLAYER::PLAYER_PED_ID();
        out->ped = me;
        out->model = me.valid() ? modelOf(me) : 0;
        out->health = me.valid() ? ENTITY::GET_ENTITY_HEALTH(me) : -1;
        out->maxHealth = me.valid() ? PED::GET_PED_MAX_HEALTH(me) : -1;
        out->weapon = me.valid() ? currentWeapon(me) : 0;
        out->armed = me.valid() ? WEAPON::IS_PED_ARMED(me, 7) : FALSE;
        out->gpCamRendering = nativeExists(0xB7CB1BED799F158Eull) ? CAM::IS_GAMEPLAY_CAM_RENDERING() : -1;
        out->gpCam = nativeExists(0xF467A691A6ACDFDFull) ? CAM::GET_GAMEPLAY_CAM_COORD() : Vector3{};
        out->finalCam = nativeExists(0x13D4BE90ACAD1FDAull) ? CAM::GET_FINAL_RENDERED_CAM_COORD() : Vector3{};
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (code) *code = GetExceptionCode();
        return false;
    }
}

// ---- in-game probe state -----------------------------------------------------------------------
struct GameState {
    Runner runner;
    bool announced = false;
    bool prevKeyDown = false;
    int sub = 0;
    uint64_t subAt = 0;

    // Trunk probe state
    Vehicle car{};
    bool carOwned = false;
    int carNumDoors = -1;
    int doorIdx = 0;
    bool doorPeakOpen = false;
    std::string openedDoors;

    // Scenario probe state
    int scenIdx = 0;
    bool scenAny = false;
    bool scenHash = false;
    bool scenActive = false;
    std::string scenActivated;

    // Prop attach state
    Object prop{};
    int propBone = -1;

    // Player model probe state
    uint64_t origModel = 0;
    uint64_t targetModel = 0;
    bool reqTarget = false;
    bool reqOrig = false;
    PlayerSnapshot snapBefore{};
    PlayerSnapshot snapSwapped{};
    PlayerSnapshot snapAfter{};
    look::Clothes savedClothes;
    bool haveSavedClothes = false;
    uint32_t restoreOutfit = 0xFFFFFFFFu;
    bool outfitRestored = false;
};

GameState g_probes;

inline std::string fmtCrash(const char* what, DWORD code) {
    char buf[128];
    std::snprintf(buf, sizeof buf, "%s exception=0x%08lX", what, static_cast<unsigned long>(code));
    return buf;
}

inline void logSnapshot(const char* tag, const PlayerSnapshot& s) {
    logf("probe: player_model: %s ped={0x%llX,0x%llX} model=0x%016llX hp=%d/%d weapon=0x%llX armed=%d gpCam=%d gp=(%.1f,%.1f,%.1f) final=(%.1f,%.1f,%.1f)",
         tag, static_cast<unsigned long long>(s.ped.a), static_cast<unsigned long long>(s.ped.b),
         static_cast<unsigned long long>(s.model), s.health, s.maxHealth,
         static_cast<unsigned long long>(s.weapon), static_cast<int>(s.armed),
         static_cast<int>(s.gpCamRendering), s.gpCam.x, s.gpCam.y, s.gpCam.z,
         s.finalCam.x, s.finalCam.y, s.finalCam.z);
}

inline int countOtherPlayers() {
    int n = 0;
    for (const auto& [id, rm] : g_remotes)
        if (id != kMirrorId && rm.kind == ENTITY_PLAYER && !rm.left && !rm.crowd) ++n;
    return n;
}

inline void cleanupGame(Resources& res) {
    GameState& s = g_probes;
    if (res.propAttached && s.prop.valid() && ENTITY::DOES_ENTITY_EXIST(s.prop)) {
        DWORD ex = 0;
        if (!sehDetachEntity(s.prop, TRUE, TRUE, &ex))
            logf("probe: cleanup: DETACH_ENTITY crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        res.propAttached = false;
    }
    if (res.spawnedProp && s.prop.valid()) {
        DWORD ex = 0;
        if (!sehDeleteObject(s.prop, &ex))
            logf("probe: cleanup: DELETE_OBJECT crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        s.prop = Object{};
        res.spawnedProp = false;
    }
    if (res.carDoorOpened && s.car.valid() && ENTITY::DOES_ENTITY_EXIST(s.car) && s.doorIdx >= 0 && s.doorIdx < 8) {
        DWORD ex = 0;
        if (!sehSetDoorShut(s.car, s.doorIdx, FALSE, &ex))
            logf("probe: cleanup: SET_VEHICLE_DOOR_SHUT crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        res.carDoorOpened = false;
    }
    if (res.spawnedCar && s.carOwned && s.car.valid()) {
        DWORD ex = 0;
        if (!sehDeleteVehicle(s.car, &ex))
            logf("probe: cleanup: DELETE_VEHICLE crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        s.carOwned = false;
        res.spawnedCar = false;
    }
    s.car = Vehicle{};
    if (res.tasksIssued) {
        Ped meNow = PLAYER::PLAYER_PED_ID();
        if (meNow.valid()) {
            DWORD ex = 0;
            if (!sehClearPedTasks(meNow, FALSE, &ex))
                logf("probe: cleanup: CLEAR_PED_TASKS crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        }
        res.tasksIssued = false;
    }
    if (res.outfitPending) {
        if (clothes::good(s.restoreOutfit)) clothes::freeOutfit(s.restoreOutfit);
        s.restoreOutfit = 0xFFFFFFFFu;
        res.outfitPending = false;
    }
    if (res.modelSwapped && s.origModel) {
        logf("probe: cleanup: restoring player model to 0x%016llX", static_cast<unsigned long long>(s.origModel));
        DWORD ex = 0;
        sehRequestModel64(s.origModel, FALSE, &ex);
        if (!sehSetPlayerModel64(PLAYER::GET_PLAYER_INDEX(), s.origModel, FALSE, &ex))
            logf("probe: cleanup: SET_PLAYER_MODEL restore crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        res.modelSwapped = false;
        if (s.haveSavedClothes && !s.savedClothes.empty()) {
            Ped meNow = PLAYER::PLAYER_PED_ID();
            if (meNow.valid() && clothes::dressable(meNow)) {
                look::Clothes put;
                uint32_t o = clothes::make(meNow, s.savedClothes, put);
                if (clothes::good(o)) {
                    if (clothes::isLoaded(o)) clothes::putOn(meNow, o);
                    clothes::freeOutfit(o);
                }
            }
        }
    }
    if (s.reqTarget && s.targetModel) { sehReleaseModel64(s.targetModel, nullptr); s.reqTarget = false; }
    if (s.reqOrig && s.origModel) { sehReleaseModel64(s.origModel, nullptr); s.reqOrig = false; }
    s.sub = 0;
}

inline StepResult runWitnesses(Ped me) {
    if (!nativeExists(0xD7790B74961E7E88ull))
        return {Outcome::Skipped, "ARE_WITNESSES_ACTIVE (0xD7790B74961E7E88) not in this build"};
    g_probes.runner.liveDetail = "Checking ARE_WITNESSES_ACTIVE (read-only)";
    logf("probe: witnesses: call ARE_WITNESSES_ACTIVE(me={0x%llX,0x%llX})",
         static_cast<unsigned long long>(me.a), static_cast<unsigned long long>(me.b));
    BOOL active = FALSE;
    DWORD ex = 0;
    if (!sehWitnessesActive(me, &active, &ex))
        return {Outcome::CrashedCaught, fmtCrash("ARE_WITNESSES_ACTIVE", ex)};
    char buf[64];
    std::snprintf(buf, sizeof buf, "ARE_WITNESSES_ACTIVE(me)=%d", static_cast<int>(active));
    return {Outcome::Ok, buf};
}

inline StepResult runHandsUp(Ped me, uint64_t now, Resources& res) {
    GameState& s = g_probes;
    if (s.sub == 0) {
        if (!nativeExists(0x865806EF0D154CE6ull))
            return {Outcome::Skipped, "TASK_HANDS_UP (0x865806EF0D154CE6) not in this build"};
        s.runner.liveDetail = "TASK_HANDS_UP (holding 1.5s)...";
        logf("probe: hands_up: call TASK_HANDS_UP(me, durationMs=2500, facingPed=none, timeToFace=0, flags=0)");
        DWORD ex = 0;
        if (!sehTaskHandsUp(me, 2500, &ex))
            return {Outcome::CrashedCaught, fmtCrash("TASK_HANDS_UP", ex)};
        res.tasksIssued = true;
        s.sub = 1;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }
    if (now - s.subAt < 1500) return {Outcome::Pending, ""};
    logf("probe: hands_up: call CLEAR_PED_TASKS(me, p1=0, p2=0)");
    DWORD ex = 0;
    if (!sehClearPedTasks(me, FALSE, &ex))
        return {Outcome::CrashedCaught, fmtCrash("CLEAR_PED_TASKS", ex)};
    res.tasksIssued = false;
    s.sub = 0;
    return {Outcome::Ok, "TASK_HANDS_UP(2500ms) issued and cleared after 1500ms"};
}

inline StepResult runTrunk(Ped me, uint64_t now, Resources& res) {
    GameState& s = g_probes;
    if (s.sub == 0) {
        if (!nativeExists(0x5B98DBEDAAF31C6Dull) || !nativeExists(0xE02F15F695C3DB46ull) ||
            !nativeExists(0xC3856EF8851E6EEBull))
            return {Outcome::Skipped, "vehicle door natives missing in this build"};
        s.car = Vehicle{};
        s.carOwned = false;
        s.carNumDoors = -1;
        s.doorIdx = 0;
        s.openedDoors.clear();

        Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        float h = ENTITY::GET_ENTITY_HEADING(me);
        Vector3 pos = vec(at.x - std::sin(h) * 4.5f, at.y + std::cos(h) * 4.5f, at.z + 0.2f);
        float carH = h + 1.5707963f;  // angled broadside so doors and trunk are easy to see
        s.runner.liveDetail = "TRUNK: spawning test car...";
        logf("probe: trunk: spawnVehicle(model=0x%016llX, pos=(%.1f,%.1f,%.1f), heading=%.2f)",
             static_cast<unsigned long long>(kCarModels[0]), pos.x, pos.y, pos.z, carH);
        BOOL made = spawnVehicle(kCarModels[0], pos, carH, &s.car);
        if (made && s.car.valid() && ENTITY::DOES_ENTITY_EXIST(s.car)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(s.car, TRUE, TRUE);
            s.carOwned = true;
            res.spawnedCar = true;
            logf("probe: trunk: using probe-spawned car model=0x%016llX", static_cast<unsigned long long>(kCarModels[0]));
        } else {
            logf("probe: trunk: spawnVehicle failed; calling GET_PLAYERS_LAST_VEHICLE()");
            DWORD ex = 0;
            if (!sehGetPlayersLastVehicle(&s.car, &ex))
                return {Outcome::CrashedCaught, fmtCrash("GET_PLAYERS_LAST_VEHICLE", ex)};
            if (!s.car.valid() || !ENTITY::DOES_ENTITY_EXIST(s.car))
                return {Outcome::Failed, "spawnVehicle failed and GET_PLAYERS_LAST_VEHICLE returned none"};
            logf("probe: trunk: using player last car model=0x%016llX (will not delete)",
                 static_cast<unsigned long long>(modelOf(s.car)));
        }
        if (nativeExists(0x187C68171888220Cull)) {
            DWORD ex = 0;
            if (sehGetNumDoors(s.car, &s.carNumDoors, &ex))
                logf("probe: trunk: GET_NUMBER_OF_VEHICLE_DOORS=%d", s.carNumDoors);
            else
                logf("probe: trunk: GET_NUMBER_OF_VEHICLE_DOORS crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
        }
        s.sub = 1;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 1) {
        if (s.doorIdx >= 8) {
            const bool wasOwned = s.carOwned;
            if (s.carOwned && s.car.valid()) {
                DWORD ex = 0;
                if (!sehDeleteVehicle(s.car, &ex))
                    logf("probe: trunk: DELETE_VEHICLE crashed-caught 0x%08lX", static_cast<unsigned long>(ex));
                s.carOwned = false;
                res.spawnedCar = false;
            }
            s.car = Vehicle{};
            s.sub = 0;
            char buf[160];
            std::snprintf(buf, sizeof buf, "source=%s numDoors=%d fully_open_indexes=[%s]",
                          wasOwned ? "spawned" : "last",
                          s.carNumDoors, s.openedDoors.empty() ? "none" : s.openedDoors.c_str());
            if (s.openedDoors.empty())
                return {Outcome::Failed, std::string("no door 0..7 reported IS_VEHICLE_DOOR_FULLY_OPEN=1; ") + buf};
            return {Outcome::Ok, buf};
        }
        if (!ENTITY::DOES_ENTITY_EXIST(s.car)) {
            s.sub = 0;
            return {Outcome::Failed, "vehicle disappeared during door sweep"};
        }
        char uiBuf[96];
        std::snprintf(uiBuf, sizeof uiBuf, "DOOR INDEX %d / 7 -> OPENING (watch which door moves)", s.doorIdx);
        s.runner.liveDetail = uiBuf;
        logf("probe: trunk: call SET_VEHICLE_DOOR_OPEN(veh, door=%d, loose=0, instant=0)", s.doorIdx);
        DWORD ex = 0;
        if (!sehSetDoorOpen(s.car, s.doorIdx, FALSE, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("SET_VEHICLE_DOOR_OPEN", ex)};
        res.carDoorOpened = true;
        s.doorPeakOpen = false;
        s.sub = 2;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 2) {
        BOOL isOpen = FALSE;
        DWORD ex = 0;
        if (!sehIsDoorFullyOpen(s.car, s.doorIdx, &isOpen, &ex))
            return {Outcome::CrashedCaught, fmtCrash("IS_VEHICLE_DOOR_FULLY_OPEN", ex)};
        if (isOpen) s.doorPeakOpen = true;
        char uiBuf[96];
        std::snprintf(uiBuf, sizeof uiBuf, "DOOR INDEX %d / 7 -> OPEN (fullyOpen=%d)", s.doorIdx, s.doorPeakOpen ? 1 : 0);
        s.runner.liveDetail = uiBuf;
        if (now - s.subAt < 900) return {Outcome::Pending, ""};
        logf("probe: trunk: door %d open -> IS_VEHICLE_DOOR_FULLY_OPEN=%d (peak=%d)",
             s.doorIdx, static_cast<int>(isOpen), s.doorPeakOpen ? 1 : 0);
        if (s.doorPeakOpen) {
            if (!s.openedDoors.empty()) s.openedDoors += ",";
            s.openedDoors += std::to_string(s.doorIdx);
        }
        std::snprintf(uiBuf, sizeof uiBuf, "DOOR INDEX %d / 7 -> SHUTTING", s.doorIdx);
        s.runner.liveDetail = uiBuf;
        logf("probe: trunk: call SET_VEHICLE_DOOR_SHUT(veh, door=%d, instant=0)", s.doorIdx);
        if (!sehSetDoorShut(s.car, s.doorIdx, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("SET_VEHICLE_DOOR_SHUT", ex)};
        s.sub = 3;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    // s.sub == 3: wait after shut then advance
    if (now - s.subAt < 500) return {Outcome::Pending, ""};
    BOOL afterShut = FALSE;
    DWORD ex = 0;
    if (!sehIsDoorFullyOpen(s.car, s.doorIdx, &afterShut, &ex))
        return {Outcome::CrashedCaught, fmtCrash("IS_VEHICLE_DOOR_FULLY_OPEN", ex)};
    logf("probe: trunk: door %d shut -> IS_VEHICLE_DOOR_FULLY_OPEN=%d", s.doorIdx, static_cast<int>(afterShut));
    res.carDoorOpened = false;
    ++s.doorIdx;
    s.sub = 1;
    return {Outcome::Pending, ""};
}

inline StepResult runScenario(Ped me, uint64_t now, Resources& res) {
    static const char* kNames[] = {
        "WORLD_HUMAN_STAND_IMPATIENT",
        "WORLD_HUMAN_SMOKING",
        "WORLD_HUMAN_STAND_MOBILE",
        "WORLD_HUMAN_CLIPBOARD",
    };
    constexpr int kCount = static_cast<int>(sizeof(kNames) / sizeof(kNames[0]));
    GameState& s = g_probes;

    if (s.sub == 0) {
        if (!nativeExists(0xEDD6EAB0ADB4ABC9ull))
            return {Outcome::Skipped, "TASK_START_SCENARIO_IN_PLACE_HASH (0xEDD6EAB0ADB4ABC9) not in this build"};
        s.scenIdx = 0;
        s.scenActivated.clear();
        s.sub = 1;
    }

    if (s.sub == 1) {
        if (s.scenIdx >= kCount) {
            s.sub = 0;
            if (!s.scenActivated.empty())
                return {Outcome::Ok, std::string("activated=[") + s.scenActivated + "]"};
            return {Outcome::Failed, "no scenario reported active (4 joaat hashes tried, no crash)"};
        }
        const char* name = kNames[s.scenIdx];
        uint32_t h = joaat(name);
        s.runner.liveDetail = std::string("SCENARIO ") + std::to_string(s.scenIdx + 1) + "/" +
                              std::to_string(kCount) + ": " + name;
        logf("probe: scenario: call TASK_START_SCENARIO_IN_PLACE_HASH(me, '%s'=0x%08X, p2=2000, p3=1, p4=0, p5=-1.0, p6=0)",
             name, h);
        DWORD ex = 0;
        if (!sehStartScenarioHash(me, h, 2000, TRUE, 0, -1.0f, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("TASK_START_SCENARIO_IN_PLACE_HASH", ex)};
        res.tasksIssued = true;
        s.scenAny = s.scenHash = s.scenActive = false;
        s.sub = 2;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 2) {
        const char* name = kNames[s.scenIdx];
        uint32_t h = joaat(name);
        BOOL uAny = -1, uHash = -1, act = -1;
        DWORD ex = 0;
        if (!sehScenarioQuery(me, h, &uAny, &uHash, &act, &ex))
            return {Outcome::CrashedCaught, fmtCrash("scenario query", ex)};
        if (uAny == 1) s.scenAny = true;
        if (uHash == 1) s.scenHash = true;
        if (act == 1) s.scenActive = true;
        if (now - s.subAt < 1200) return {Outcome::Pending, ""};
        logf("probe: scenario: '%s' (0x%08X) -> usingAny=%d usingHash=%d active=%d (peak %d/%d/%d)",
             name, h, static_cast<int>(uAny), static_cast<int>(uHash), static_cast<int>(act),
             s.scenAny ? 1 : 0, s.scenHash ? 1 : 0, s.scenActive ? 1 : 0);
        if (s.scenAny || s.scenHash || s.scenActive) {
            if (!s.scenActivated.empty()) s.scenActivated += ",";
            s.scenActivated += name;
        }
        logf("probe: scenario: call CLEAR_PED_TASKS(me, p1=0, p2=0)");
        if (!sehClearPedTasks(me, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("CLEAR_PED_TASKS", ex)};
        res.tasksIssued = false;
        s.sub = 3;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    // s.sub == 3: brief pause before next scenario
    if (now - s.subAt < 250) return {Outcome::Pending, ""};
    ++s.scenIdx;
    s.sub = 1;
    return {Outcome::Pending, ""};
}

inline StepResult runPropAttach(Ped me, uint64_t now, Resources& res) {
    GameState& s = g_probes;
    if (s.sub == 0) {
        if (!nativeExists(0x54F86920946442C7ull) || !nativeExists(0x40A63F48119529C5ull) ||
            !nativeExists(0x4071352C9B321629ull) || !nativeExists(0x3893EDB145357016ull))
            return {Outcome::Skipped, "attach/detach/bone natives missing in this build"};
        BOOL valid = -1, inCd = -1, isPed = -1, loaded = -1;
        DWORD ex = 0;
        if (!sehModelInfo(kRepoPropModel, &valid, &inCd, &isPed, &loaded, &ex))
            return {Outcome::CrashedCaught, fmtCrash("IS_MODEL_VALID(prop)", ex)};
        logf("probe: prop_attach: repo object model 0x%016llX (vicehook/docs/SPAWNING.md) valid=%d inCd=%d loaded=%d",
             static_cast<unsigned long long>(kRepoPropModel), static_cast<int>(valid),
             static_cast<int>(inCd), static_cast<int>(loaded));
        if (valid == 0)
            return {Outcome::Skipped, "repo object model 0x69A90EE1885248A2 not valid in this build"};

        Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        float h = ENTITY::GET_ENTITY_HEADING(me);
        Vector3 pos = vec(at.x - std::sin(h) * 1.5f, at.y + std::cos(h) * 1.5f, at.z + 0.5f);
        s.runner.liveDetail = "PROP ATTACH: spawning repo object...";
        logf("probe: prop_attach: spawnObject(model=0x%016llX, pos=(%.1f,%.1f,%.1f))",
             static_cast<unsigned long long>(kRepoPropModel), pos.x, pos.y, pos.z);
        s.prop = Object{};
        BOOL made = spawnObject(kRepoPropModel, pos, &s.prop);
        if (!made || !s.prop.valid() || !ENTITY::DOES_ENTITY_EXIST(s.prop))
            return {Outcome::Failed, "spawnObject(0x69A90EE1885248A2) refused or entity missing"};
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(s.prop, TRUE, TRUE);
        res.spawnedProp = true;

        s.propBone = -1;
        logf("probe: prop_attach: call GET_ENTITY_BONE_INDEX_BY_NAME(me, skel_r_hand=0x%08X)", kRightHandBoneHash);
        if (!sehGetBoneIndexByName(me, kRightHandBoneHash, &s.propBone, &ex))
            return {Outcome::CrashedCaught, fmtCrash("GET_ENTITY_BONE_INDEX_BY_NAME", ex)};
        logf("probe: prop_attach: bone skel_r_hand -> index=%d", s.propBone);

        logf("probe: prop_attach: call ATTACH_ENTITY_TO_ENTITY(prop, me, bone=%d, pos=(0,0,0), rot=(0,0,0), p5=0, p6=0, p7=0, p8=1, p9=2)",
             s.propBone);
        if (!sehAttachEntity(s.prop, me, s.propBone, vec(0.f, 0.f, 0.f), vec(0.f, 0.f, 0.f),
                             FALSE, FALSE, FALSE, TRUE, 2, &ex))
            return {Outcome::CrashedCaught, fmtCrash("ATTACH_ENTITY_TO_ENTITY", ex)};
        res.propAttached = true;
        char uiBuf[96];
        std::snprintf(uiBuf, sizeof uiBuf, "PROP ATTACH: attached to bone %d (holding 1s)...", s.propBone);
        s.runner.liveDetail = uiBuf;
        s.sub = 1;
        s.subAt = nowMs();
        return {Outcome::Pending, ""};
    }

    if (now - s.subAt < 1000) return {Outcome::Pending, ""};

    BOOL att = FALSE, attMe = -1;
    DWORD ex = 0;
    if (!sehIsEntityAttached(s.prop, me, &att, &attMe, &ex))
        return {Outcome::CrashedCaught, fmtCrash("IS_ENTITY_ATTACHED", ex)};
    logf("probe: prop_attach: attached readback IS_ENTITY_ATTACHED=%d IS_ENTITY_ATTACHED_TO_ENTITY=%d",
         static_cast<int>(att), static_cast<int>(attMe));

    logf("probe: prop_attach: call DETACH_ENTITY(prop, p1=1, p2=1)");
    if (!sehDetachEntity(s.prop, TRUE, TRUE, &ex))
        return {Outcome::CrashedCaught, fmtCrash("DETACH_ENTITY", ex)};
    res.propAttached = false;

    BOOL attAfter = FALSE, attMeAfter = -1;
    if (!sehIsEntityAttached(s.prop, me, &attAfter, &attMeAfter, &ex))
        return {Outcome::CrashedCaught, fmtCrash("IS_ENTITY_ATTACHED(after detach)", ex)};
    logf("probe: prop_attach: after detach IS_ENTITY_ATTACHED=%d IS_ENTITY_ATTACHED_TO_ENTITY=%d; deleting object",
         static_cast<int>(attAfter), static_cast<int>(attMeAfter));

    if (!sehDeleteObject(s.prop, &ex))
        return {Outcome::CrashedCaught, fmtCrash("DELETE_OBJECT", ex)};
    bool existsAfter = ENTITY::DOES_ENTITY_EXIST(s.prop) != FALSE;
    s.prop = Object{};
    res.spawnedProp = false;
    s.sub = 0;

    char buf[160];
    std::snprintf(buf, sizeof buf, "model=0x%016llX bone=%d attached=%d attachedToMe=%d afterDetach=%d existsAfterDelete=%d",
                  static_cast<unsigned long long>(kRepoPropModel), s.propBone,
                  static_cast<int>(att), static_cast<int>(attMe),
                  static_cast<int>(attAfter), existsAfter ? 1 : 0);
    if (att && !attAfter && !existsAfter) return {Outcome::Ok, buf};
    return {Outcome::Failed, buf};
}

inline StepResult runPlayerModel(Ped me, uint64_t now, Resources& res) {
    GameState& s = g_probes;
    if (s.sub == 0) {
        if (!nativeExists(0x895CEAF912BFC7FFull) || !nativeExists(0x9DB903CF05D701C5ull) ||
            !nativeExists(0x622A2E49ED7C4747ull))
            return {Outcome::Skipped, "SET_PLAYER_MODEL/REQUEST_MODEL/HAS_MODEL_LOADED missing"};
        DWORD ex = 0;
        if (!sehPlayerSnapshot(&s.snapBefore, &ex))
            return {Outcome::CrashedCaught, fmtCrash("snapshot(before)", ex)};
        logSnapshot("before", s.snapBefore);

        s.origModel = s.snapBefore.model;
        if (!s.origModel)
            return {Outcome::Skipped, "original player model hash is 0"};
        s.targetModel = (s.origModel != kRepoPedModel) ? kRepoPedModel : kAltPedModel;
        s.outfitRestored = false;
        s.restoreOutfit = 0xFFFFFFFFu;
        clothes::start();
        s.haveSavedClothes = clothes::worn(me, s.savedClothes);
        logf("probe: player_model: saved outfit captured=%d pieces=%zu",
             s.haveSavedClothes ? 1 : 0, s.savedClothes.size());

        BOOL oValid = -1, oCd = -1, oPed = -1, oLoad = -1;
        BOOL tValid = -1, tCd = -1, tPed = -1, tLoad = -1;
        if (!sehModelInfo(s.origModel, &oValid, &oCd, &oPed, &oLoad, &ex))
            return {Outcome::CrashedCaught, fmtCrash("IS_MODEL_VALID(orig)", ex)};
        if (!sehModelInfo(s.targetModel, &tValid, &tCd, &tPed, &tLoad, &ex))
            return {Outcome::CrashedCaught, fmtCrash("IS_MODEL_VALID(target)", ex)};
        logf("probe: player_model: orig=0x%016llX valid=%d cd=%d ped=%d loaded=%d | target=0x%016llX valid=%d cd=%d ped=%d loaded=%d",
             static_cast<unsigned long long>(s.origModel), static_cast<int>(oValid), static_cast<int>(oCd),
             static_cast<int>(oPed), static_cast<int>(oLoad),
             static_cast<unsigned long long>(s.targetModel), static_cast<int>(tValid), static_cast<int>(tCd),
             static_cast<int>(tPed), static_cast<int>(tLoad));
        if (oValid == 0)
            return {Outcome::Skipped, "origModel not valid (refusing swap without safe restore)"};
        if (tValid == 0 || tPed == 0)
            return {Outcome::Skipped, "target repo ped model not valid"};

        s.runner.liveDetail = "PLAYER MODEL: loading target ped model...";
        logf("probe: player_model: call REQUEST_MODEL(model=0x%016llX, p1=0)",
             static_cast<unsigned long long>(s.targetModel));
        if (!sehRequestModel64(s.targetModel, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("REQUEST_MODEL(target)", ex)};
        s.reqTarget = true;
        s.sub = 1;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 1) {
        BOOL loaded = FALSE;
        DWORD ex = 0;
        if (!sehHasModelLoaded64(s.targetModel, &loaded, &ex))
            return {Outcome::CrashedCaught, fmtCrash("HAS_MODEL_LOADED(target)", ex)};
        if (!loaded) {
            if (now - s.subAt >= 4000)
                return {Outcome::Failed, "target model did not load within 4000 ms"};
            return {Outcome::Pending, ""};
        }
        int pIdx = PLAYER::GET_PLAYER_INDEX();
        s.runner.liveDetail = "PLAYER MODEL: calling SET_PLAYER_MODEL (swap)...";
        logf("probe: player_model: call SET_PLAYER_MODEL(playerIdx=%d, model=0x%016llX, p2=0)",
             pIdx, static_cast<unsigned long long>(s.targetModel));
        if (!sehSetPlayerModel64(pIdx, s.targetModel, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("SET_PLAYER_MODEL(target)", ex)};
        res.modelSwapped = true;
        s.sub = 2;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 2) {
        if (now - s.subAt < 1500) return {Outcome::Pending, ""};
        DWORD ex = 0;
        if (!sehPlayerSnapshot(&s.snapSwapped, &ex))
            return {Outcome::CrashedCaught, fmtCrash("snapshot(swapped)", ex)};
        logSnapshot("swapped", s.snapSwapped);

        s.runner.liveDetail = "PLAYER MODEL: loading original model to restore...";
        logf("probe: player_model: call REQUEST_MODEL(origModel=0x%016llX, p1=0)",
             static_cast<unsigned long long>(s.origModel));
        if (!sehRequestModel64(s.origModel, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("REQUEST_MODEL(orig)", ex)};
        s.reqOrig = true;
        s.sub = 3;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 3) {
        BOOL loaded = FALSE;
        DWORD ex = 0;
        if (!sehHasModelLoaded64(s.origModel, &loaded, &ex))
            return {Outcome::CrashedCaught, fmtCrash("HAS_MODEL_LOADED(orig)", ex)};
        if (!loaded && now - s.subAt < 4000) return {Outcome::Pending, ""};
        int pIdx = PLAYER::GET_PLAYER_INDEX();
        s.runner.liveDetail = "PLAYER MODEL: restoring original model...";
        logf("probe: player_model: call SET_PLAYER_MODEL(playerIdx=%d, origModel=0x%016llX, p2=0) [restore]",
             pIdx, static_cast<unsigned long long>(s.origModel));
        if (!sehSetPlayerModel64(pIdx, s.origModel, FALSE, &ex))
            return {Outcome::CrashedCaught, fmtCrash("SET_PLAYER_MODEL(restore)", ex)};
        res.modelSwapped = false;
        if (s.reqTarget) { sehReleaseModel64(s.targetModel, nullptr); s.reqTarget = false; }
        if (s.reqOrig) { sehReleaseModel64(s.origModel, nullptr); s.reqOrig = false; }
        s.sub = 4;
        s.subAt = now;
        return {Outcome::Pending, ""};
    }

    if (s.sub == 4) {
        if (now - s.subAt < 500) return {Outcome::Pending, ""};
        Ped meNow = PLAYER::PLAYER_PED_ID();
        if (s.haveSavedClothes && !s.savedClothes.empty() && meNow.valid() && clothes::dressable(meNow)) {
            look::Clothes put;
            s.restoreOutfit = clothes::make(meNow, s.savedClothes, put);
            if (clothes::good(s.restoreOutfit)) {
                res.outfitPending = true;
                s.runner.liveDetail = "PLAYER MODEL: restoring saved outfit...";
                logf("probe: player_model: restoring outfit (%zu pieces)", put.size());
                s.sub = 5;
                s.subAt = now;
                return {Outcome::Pending, ""};
            }
        }
        s.sub = 6;
    }

    if (s.sub == 5) {
        Ped meNow = PLAYER::PLAYER_PED_ID();
        if (clothes::isLoaded(s.restoreOutfit)) {
            s.outfitRestored = meNow.valid() && clothes::putOn(meNow, s.restoreOutfit);
            clothes::freeOutfit(s.restoreOutfit);
            s.restoreOutfit = 0xFFFFFFFFu;
            res.outfitPending = false;
            logf("probe: player_model: outfit putOn=%d", s.outfitRestored ? 1 : 0);
            s.sub = 6;
        } else if (now - s.subAt >= 3500) {
            clothes::freeOutfit(s.restoreOutfit);
            s.restoreOutfit = 0xFFFFFFFFu;
            res.outfitPending = false;
            logf("probe: player_model: outfit restore timed out");
            s.sub = 6;
        } else {
            return {Outcome::Pending, ""};
        }
    }

    // s.sub == 6: final snapshot
    DWORD ex = 0;
    if (!sehPlayerSnapshot(&s.snapAfter, &ex))
        return {Outcome::CrashedCaught, fmtCrash("snapshot(after)", ex)};
    logSnapshot("after", s.snapAfter);
    s.sub = 0;

    bool swappedOk = s.snapSwapped.model == s.targetModel;
    bool restoredOk = s.snapAfter.model == s.origModel;
    char buf[220];
    std::snprintf(buf, sizeof buf, "swapped=%d(0x%016llX) restored=%d(0x%016llX) hp=%d->%d->%d weapon=0x%llX->0x%llX gpCam=%d->%d outfit=%d",
                  swappedOk ? 1 : 0, static_cast<unsigned long long>(s.snapSwapped.model),
                  restoredOk ? 1 : 0, static_cast<unsigned long long>(s.snapAfter.model),
                  s.snapBefore.health, s.snapSwapped.health, s.snapAfter.health,
                  static_cast<unsigned long long>(s.snapBefore.weapon),
                  static_cast<unsigned long long>(s.snapAfter.weapon),
                  static_cast<int>(s.snapBefore.gpCamRendering),
                  static_cast<int>(s.snapAfter.gpCamRendering),
                  s.outfitRestored ? 1 : 0);
    if (swappedOk && restoredOk) return {Outcome::Ok, buf};
    return {Outcome::Failed, buf};
}

inline void drawHud(uint64_t now) {
    const GameState& s = g_probes;
    const Runner& r = s.runner;
    const float x = 0.52f, y = 0.02f, w = 0.46f;
    char line1[160], line2[192], line3[192];

    if (r.running) {
        const StepSpec& sp = kSteps[r.cur];
        std::snprintf(line1, sizeof line1, "PILLAR PROBES RUNNING  [%s: stop & restore]", kToggleKeyName);
        std::snprintf(line2, sizeof line2, "Step %d/%d: %s  (%.1fs / %.0fs)",
                      r.cur + 1, kStepCount, sp.name,
                      static_cast<double>(r.stepElapsed(now)) / 1000.0,
                      static_cast<double>(sp.timeoutMs) / 1000.0);
        std::snprintf(line3, sizeof line3, "%s", r.liveDetail.empty() ? "running..." : r.liveDetail.c_str());
        drawRect(x, y, w, 0.082f, 0x0A0E16D8u);
        drawText(line1, x + 0.008f, y + 0.006f, 0.017f, 0xFFD060FFu, 0);
        drawText(line2, x + 0.008f, y + 0.030f, 0.016f, 0xFFFFFFE6u, 0);
        drawText(line3, x + 0.008f, y + 0.054f, 0.018f, 0x40F0D8FFu, 0);
        return;
    }

    bool showNotice = !r.lastNotice.empty() && now - r.lastNoticeAt < 6000;
    bool showSummary = r.finished && now - r.finishedAt < 15000;
    float h = (showNotice || showSummary) ? 0.058f : 0.032f;
    drawRect(x, y, w, h, 0x0A0E16B8u);
    std::snprintf(line1, sizeof line1, "PILLAR PROBES  [%s: %s]  (model=%s)",
                  kToggleKeyName, r.finished ? "run again" : "start on foot",
                  modelEnabled(r.cfg) ? "ON" : "off");
    drawText(line1, x + 0.008f, y + 0.006f, 0.016f, 0x80E8FFFFu, 0);
    if (showNotice) {
        drawText(r.lastNotice.c_str(), x + 0.008f, y + 0.030f, 0.016f, 0xFF6868FFu, 0);
    } else if (showSummary) {
        std::string sum = r.summaryLine();
        if (sum.size() > 90) sum.resize(90);
        drawText(sum.c_str(), x + 0.008f, y + 0.030f, 0.015f, 0x90FF90FFu, 0);
    }
}

inline void step(Ped me, uint64_t now) {
    Config cfg{g_cfg.dev, g_cfg.pillarProbes, g_cfg.pillarProbesModel};
    if (!enabled(cfg)) return;

    GameState& s = g_probes;
    s.runner.cfg = cfg;
    if (!s.announced) {
        s.announced = true;
        logf("probe: ready (press %s on foot to start/stop; pillar_probes_model=%d)",
             kToggleKeyName, modelEnabled(cfg) ? 1 : 0);
    }

    bool keyNow = gameInFront() && !ui::g_menuOpen && !ui::g_typing &&
                  ((GetAsyncKeyState(kToggleKey) & 0x8000) != 0);
    bool pressed = keyNow && !s.prevKeyDown;
    s.prevKeyDown = keyNow;

    auto logFn = [](const std::string& line) { logf("%s", line.c_str()); };

    if (pressed) {
        if (s.runner.running) {
            logf("probe: stop requested (%s)", kToggleKeyName);
            s.runner.stop(now, cleanupGame, logFn);
        } else {
            StartContext ctx;
            ctx.otherPlayers = countOtherPlayers();
            ctx.onFoot = me.valid() && !PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
            ctx.alive = me.valid() && !ENTITY::IS_ENTITY_DEAD(me);
            GateResult g = s.runner.start(ctx, now);
            if (g != GateResult::Allow) {
                logf("probe: refused (%s): %s (otherPlayers=%d onFoot=%d alive=%d)",
                     kToggleKeyName, gateReason(g), ctx.otherPlayers, ctx.onFoot ? 1 : 0, ctx.alive ? 1 : 0);
            } else {
                s.sub = 0;
                logf("probe: started (%s) model_probe=%d", kToggleKeyName, modelEnabled(cfg) ? 1 : 0);
            }
        }
    }

    // Someone joined while it ran: stop and put everything back, so no one sees the test car or a swapped model.
    if (s.runner.running && countOtherPlayers() > 0) {
        logf("probe: another player connected: stopping");
        s.runner.stop(now, cleanupGame, logFn);
    }

    if (s.runner.running) {
        auto stepFn = [&](StepId id, uint64_t t, uint64_t, Resources& res) -> StepResult {
            Ped curMe = PLAYER::PLAYER_PED_ID();
            if (!curMe.valid()) {
                if (id == StepId::PlayerModel) return {Outcome::Pending, ""};  // may transition briefly during swap
                return {Outcome::Failed, "PLAYER_PED_ID became invalid"};
            }
            switch (id) {
                case StepId::Witnesses: return runWitnesses(curMe);
                case StepId::HandsUp: return runHandsUp(curMe, t, res);
                case StepId::Trunk: return runTrunk(curMe, t, res);
                case StepId::Scenario: return runScenario(curMe, t, res);
                case StepId::PropAttach: return runPropAttach(curMe, t, res);
                case StepId::PlayerModel: return runPlayerModel(curMe, t, res);
                case StepId::Count: break;
            }
            return {Outcome::Skipped, "unknown step"};
        };
        s.runner.tick(now, stepFn, cleanupGame, logFn);
    }

    drawHud(now);
}
#endif  // VH_API

}  // namespace probes
