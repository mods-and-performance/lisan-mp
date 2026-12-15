// Robberies and the police between players, our side (docs/HEIST.md). The server has the rules and sends what we see
// (proto/src/heist.rs, KIND_HEIST); this shows it, and tells the server what we do: hold a gun on someone in a store,
// empty a register (our cash goes up; what went from within reach goes from everyone's game), and our wanted level.
// On a pad: hold the d-pad's right or left while a prompt is up. In the chat: /join, /cop, /quit (the server's) and
// /patrol (here).
// Included by vimp.cpp inside its anonymous namespace, after ui.h and the car command.
#pragma once
#include "held.h"
#include "shared_stars.h"

namespace heist {

enum : uint8_t { ACT_HELLO, ACT_HELP = 2, ACT_COP, ACT_QUIT, ACT_INSIDE, ACT_THREATEN, ACT_TAKE, ACT_WANTED, ACT_POLICE_CAR, ACT_HOLD, ACT_HURT, ACT_CAR, ACT_CROWD, ACT_STREETS, ACT_MARK };
enum : uint8_t { CAR_REACH, CAR_TAKEN };
enum : uint8_t { ROLE_CIV, ROLE_ROBBER, ROLE_COP };
enum : uint8_t { PHASE_NONE, PHASE_ROBBING, PHASE_GETAWAY, PHASE_PREP };
enum : uint8_t { VF_SAFE = 1, VF_OFFER = 2, VF_CUFFED = 4, VF_PLACE = 8, VF_HEAT = 16, VF_DROP = 32 };
constexpr uint32_t kPolice = 0x5AA2FF;
constexpr uint64_t kHoldMs = 600;

struct View {
    uint8_t role = 0, phase = 0, flags = 0, progress = 0, crew = 0, cops = 0;
    uint32_t cash = 0, take = 0, carry = 0;
    float at[3] = {};
    uint16_t suspect = 0;
    uint64_t policeModel = 0;
    std::string title;
};
View g_view;
int g_joinedAs = -1;        // the id we said hello as: a new one after a rejoin
int g_inside = -1;          // what we last told the server: in a building, or not
uint64_t g_insideLook = 0;
uint64_t g_cashAt = 0;      // our money last changed: shown for a while

// What the two held buttons do now; 0 (ACT_HELLO) is nothing, kPatrol is ours.
constexpr uint8_t kPatrol = 100;
struct Button { bool down = false; uint64_t since = 0; bool done = false; uint8_t does = 0; };
Button g_right, g_left;

bool g_patrolAsk = false;   // a patrol car as soon as we are outside
Vehicle g_patrol{};
uint64_t g_cuffedSeen = 0;

// The game's own police are after us as in the story (freeroam.h): while we rob, and until we have lost them.
bool g_law = false;
sharedstars::Pursuit g_pursuit;
int g_stars = 0, g_starsSaid = 0, g_earnedSaid = 0;
sharedstars::State g_shared;  // which of them are our own doing: kept over a rejoin, as the stars are

// A thing of the game's world, taken by someone.
struct Spot { uint64_t model; float at[3]; uint64_t when; unsigned misses = 0; };
std::vector<Spot> g_gone;  // hidden here: others took it
std::vector<Spot> g_lost;  // went from within our own reach just now
constexpr uint64_t kGoneMs = 600000;

void act(uint8_t action) { sendBlob(11, {action}); }
void act(uint8_t action, uint8_t value) { sendBlob(11, {action, value}); }

float gap(const float* a, const float* b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
bool same(const Spot& a, const Spot& b) { return a.model == b.model && gap(a.at, b.at) < 0.2f; }

// The game does this itself with things that were taken (its calls in the recordings have 0.5 m; two piles lie closer).
bool guardedHide(const Spot& s, bool hide) {
    __try {
        Vector3 at = vec(s.at[0], s.at[1], s.at[2]);
        // The natives' own wrappers cut the 64-bit model key to 32.
        if (hide) vh::invoke<void>(0x04C3BBD9F967B74Cull, at, 0.15f, s.model, TRUE, FALSE);  // CREATE_MODEL_HIDE
        else vh::invoke<void>(0x8909DEC5C0C7567Aull, at, 0.15f, s.model, FALSE);             // REMOVE_MODEL_HIDE
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void onGone(const std::vector<uint8_t>& b) {
    if (b.size() < 2 || b.size() != 2 + b[1] * 20u) return;
    for (size_t i = 0; i < b[1]; ++i) {
        Spot s;
        std::memcpy(&s.model, &b[2 + i * 20], 8);
        std::memcpy(s.at, &b[10 + i * 20], 12);
        if (!s.model || !std::isfinite(s.at[0]) || !std::isfinite(s.at[1]) || !std::isfinite(s.at[2])) continue;
        s.when = nowMs();
        if (std::any_of(g_gone.begin(), g_gone.end(), [&](const Spot& o) { return same(o, s); })) continue;
        logf("heist: 0x%016llX at %.2f %.2f %.2f was removed%s", (unsigned long long)s.model, s.at[0], s.at[1], s.at[2],
             guardedHide(s, true) ? "" : " (the game would not hide it)");
        g_gone.push_back(s);
    }
}

// Who another player holds, and who of ours that is (held.h).
struct Theirs {
    uint8_t state = held::FREE;
    uint64_t model = 0, heardAt = 0, firstAt = 0;
    float at[3] = {};
    Ped ped;
    held::Theirs how;
    bool given = false, gaveUp = false, deathApplied = false, saidNone = false;
    bool copy = false, tried = false;
    uint64_t missingAt = 0;
    uint8_t shown = held::FREE;  // the state whose order was given, and when
    uint64_t shownAt = 0;
};
std::map<uint32_t, Theirs> g_theirs;  // by the player's id and their number for the person
std::string nameOfRemote(uint16_t id) {
    auto f = g_remotes.find(id);
    return f != g_remotes.end() ? f->second.name : std::string("?");
}
const char* stateName(uint8_t s) {
    static const char* const kNames[] = {"left alone", "at gunpoint", "dead", "scared", "running", "fighting back"};
    return s < 6 ? kNames[s] : "?";
}
void onHeld(const std::vector<uint8_t>& b) {
    if (b.size() != 26 || b[3] > held::FIGHTS) return;
    float at[3];
    std::memcpy(at, &b[14], 12);
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return;
    uint16_t by = static_cast<uint16_t>(b[1] | (b[2] << 8)), token = static_cast<uint16_t>(b[4] | (b[5] << 8));
    Theirs& t = g_theirs[(static_cast<uint32_t>(by) << 16) | token];
    t.heardAt = nowMs();
    if (!t.firstAt) {
        t.firstAt = t.heardAt;
        std::memcpy(&t.model, &b[6], 8);
    }
    if (t.state != b[3]) logf("heist: held: player %u (%s) says their person %u is %s", by, nameOfRemote(by).c_str(), token,
                              stateName(b[3]));
    t.state = b[3];
    std::memcpy(t.at, at, 12);
}

void onBlob(const std::vector<uint8_t>& b) {
    size_t at = 0;
    auto str = [&](std::string& out) {
        if (at + 2 > b.size()) return false;
        size_t n = b[at] | (b[at + 1] << 8);
        if (at + 2 + n > b.size()) return false;
        out.assign(reinterpret_cast<const char*>(b.data() + at + 2), n);
        at += 2 + n;
        return true;
    };
    if (b.size() >= 2 && b[0] == 1) {  // a notice
        at = 2;
        std::string strong, rest;
        if (!str(strong) || !str(rest)) return;
        const uint32_t tones[] = {kit::kIce, kit::kOk, kit::kDanger, kPolice};
        logf("heist: %s %s", strong.c_str(), rest.c_str());
        ui::notice(strong, rest, tones[b[1] & 3]);
        return;
    }
    if (!b.empty() && b[0] == 2) { onGone(b); return; }
    if (!b.empty() && b[0] == 3) { onHeld(b); return; }
    if (!b.empty() && b[0] == 4) { people::onHurt(b); return; }
    if (b.size() == 6 && b[0] == 5) { crowd::onCar(static_cast<uint16_t>(b[1] | b[2] << 8), static_cast<uint16_t>(b[3] | b[4] << 8), b[5]); return; }
    if (b.size() == 3 && b[0] == 6) { crowd::setLevel(b[1], b[2]); return; }
    if (b.size() == 2 && b[0] == 7) { crowd::onStreets(b[1] != 0); return; }
    if (!b.empty() && b[0] == 8) { marks::onMark(b); return; }
    if (!b.empty() && b[0] == 10) { marks::onCrew(b); return; }  // where our crew mates are
    if (b.size() == 2 && b[0] == 9) {  // someone of the crew near us is wanted
        int stars = std::min<int>(b[1], 6);
        logf("heist: the crew is wanted: %d stars, we have %d%s", stars, g_stars, g_cfg.shareStars ? "" : " (share_stars=0: not for us)");
        if (g_cfg.shareStars) sharedstars::asked(g_shared, stars);
        return;
    }
    if (b.size() < 41 || b[0] != 0) return;
    View v;
    v.role = b[1]; v.phase = b[2]; v.flags = b[3]; v.progress = b[4]; v.crew = b[5]; v.cops = b[6];
    std::memcpy(&v.cash, &b[7], 4);
    std::memcpy(&v.take, &b[11], 4);
    std::memcpy(v.at, &b[15], 12);
    std::memcpy(&v.suspect, &b[27], 2);
    std::memcpy(&v.policeModel, &b[29], 8);
    std::memcpy(&v.carry, &b[37], 4);
    at = 41;
    if (!str(v.title)) return;
    if (v.role != g_view.role || v.phase != g_view.phase || (v.flags & (VF_OFFER | VF_SAFE)) != (g_view.flags & (VF_OFFER | VF_SAFE)) || v.take != g_view.take)
        logf("heist: role %d phase %d flags %02x, %s, taken $%u, we carry $%u, ours $%u", v.role, v.phase, v.flags, v.title.c_str(), v.take, v.carry, v.cash);
    if (v.cash != g_view.cash) g_cashAt = nowMs();
    g_view = v;
}

void onKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL wasDown, BOOL isUp) {
    Button* b = key == VK_GAMEPAD_DPAD_RIGHT ? &g_right : key == VK_GAMEPAD_DPAD_LEFT ? &g_left : nullptr;
    if (!b) return;
    if (isUp) *b = Button{};
    else if (!wasDown) { b->down = true; b->since = nowMs(); b->done = false; }
}

int guardedInterior(Vector3 at) {
    __try {
        return INTERIOR::GET_INTERIOR_AT_COORDS(at);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
bool guardedHandsUp(Ped me, int ms) {
    __try {
        TASK::TASK_HANDS_UP(me, ms, Entity{}, 0, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
BOOL guardedRoadNode(Vector3 want, float* node, float* heading) {
    __try {
        return PATHFIND::GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(want, (Any)(uintptr_t)node, (Any)(uintptr_t)heading, 1, 3.0f, FALSE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
}

float far2(Vector3 a, float x, float y) { return std::hypot(a.x - x, a.y - y); }

// The last patrol car, when nobody is in it any more: one per officer.
void dropPatrol() {
    if (!g_patrol.valid() || !ENTITY::DOES_ENTITY_EXIST(g_patrol)) { g_patrol = Vehicle{}; return; }
    for (int seat = -1; seat < 3; ++seat)
        if (pedInSeat(g_patrol, seat).valid()) { g_patrol = Vehicle{}; return; }  // someone has it: theirs now
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(g_patrol, TRUE, TRUE);
    Entity ref = g_patrol;
    vh::invoke<void>(0x73B58F071DF56F62ull, reinterpret_cast<Any>(&ref));  // DELETE_VEHICLE
    g_patrol = Vehicle{};
}

// A patrol car on the nearest road, with us at the wheel (as /car, which makes it where we look).
void patrolCar(Ped me) {
    static const uint64_t fromIni = std::strtoull(iniString("police_car", "0").c_str(), nullptr, 0);
    uint64_t model = g_view.policeModel ? g_view.policeModel : fromIni;
    bool real = model && vh::invoke<BOOL>(0xD21824F5CAB09D98ull, model);  // IS_MODEL_A_VEHICLE
    if (!real) model = kCarModels[0];
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float h = ENTITY::GET_ENTITY_HEADING(me);  // radians
    Vector3 pos = vec(at.x - std::sin(h) * 4.0f, at.y + std::cos(h) * 4.0f, at.z);
    alignas(16) float node[8] = {};
    alignas(16) float nodeH[4] = {};
    if (guardedRoadNode(at, node, nodeH) && std::isfinite(node[0]) && std::isfinite(node[2]) && far2(at, node[0], node[1]) < 80.0f &&
        std::fabs(node[2] - at.z) < 15.0f) {
        pos = vec(node[0], node[1], node[2] + 0.5f);
        // Whether it answers in degrees or radians is not known: no radians are past a turn.
        if (std::isfinite(nodeH[0])) h = std::fabs(nodeH[0]) > 6.3f ? nodeH[0] * 0.01745329f : nodeH[0];
    }
    dropPatrol();
    Vehicle v;
    BOOL ok = spawnVehicle(model, pos, h, &v);
    logf("heist: patrol car 0x%016llX at %.1f %.1f %.1f (%.0f m away, road heading %.2f): %d", (unsigned long long)model, pos.x, pos.y,
         pos.z, far2(at, pos.x, pos.y), nodeH[0], ok);
    if (!ok || !v.valid()) {
        ui::notice("Patrol car", "the game would not make it here", kit::kDanger);
        return;
    }
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, -1);  // SET_PED_INTO_VEHICLE, driver
    g_patrol = v;
    if (!real) ui::notice("Patrol car", "a normal car for now: sit in a police car and type /copcar", kPolice);
}

// "/patrol": the car without the pad.
bool command(const std::string& line) {
    if (line != "/patrol") return false;
    if (g_view.role != ROLE_COP) ui::notice("/patrol", "go on duty first (/cop)", kit::kDanger);
    else g_patrolAsk = true;
    return true;
}

// A button held long enough does its thing once.
void hold(Button& b, uint8_t does, uint64_t now) {
    if (does != b.does) {  // the prompt changed under the finger: start over
        b.does = does;
        b.since = now;
    }
    if (!does || !b.down || b.done || now - b.since < kHoldMs) return;
    b.done = true;
    if (does == kPatrol) { g_patrolAsk = true; return; }
    act(does);
    if (does == ACT_COP) g_patrolAsk = true;
}

// ---- what we do in a store ---------------------------------------------------------------------------------------

template <typename F>
int guardedInt(F f, int bad) {
    __try { return f(); } __except (EXCEPTION_EXECUTE_HANDLER) { return bad; }
}
uint64_t guardedWeapon(Ped p) {
    alignas(16) uint64_t out[4] = {};
    __try { WEAPON::GET_CURRENT_PED_WEAPON(p, reinterpret_cast<Any>(out), 0, TRUE); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return out[0];
}
// Our cash in the game (its item CURRENCY_CASH), -1: not to be read.
int wallet(Ped me) {
    constexpr uint32_t kCash = 0x7C407083;
    int inv = guardedInt([&] { return INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(me); }, 0);
    if (!inv) return -1;
    int n = guardedInt([&] { return INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv, kCash, FALSE); }, -1);
    return n > 0 ? n : guardedInt([&] { return INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv, kCash, TRUE); }, -1);
}
bool entityAt(uintptr_t e, float* out) {
    uint64_t q = 0;
    return readU64(e + 0x38, q) && q > 0x10000 && readF32(static_cast<uintptr_t>(q) + 0x90, out[0]) && readF32(static_cast<uintptr_t>(q) + 0x94, out[1]) &&
           readF32(static_cast<uintptr_t>(q) + 0x98, out[2]) && std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}
uint64_t entityKey(uintptr_t e) {
    uint64_t dyn = 0, mi = 0, key = 0;
    uint32_t idx = 0;
    if (!readU64(e + 0x20, dyn) || !dyn || !readU32(dyn + 0x5C, idx) || !(mi = modelInfoOf(idx)) || !readU64(mi + 0x60, key)) return 0;
    return key;
}

// ---- the same people at gunpoint in every game (held.h) ------------------------------------------------------------
struct Mine { Ped ped; uint16_t token = 0; uint64_t model = 0; held::Ours say; };
std::vector<Mine> g_held;

bool guardedGives(Ped p) {
    return guardedInt([&] { return PED::_IS_PED_INTIMIDATED(p); }, 0) != 0;
}
bool guardedDead(Entity e) {
    return guardedInt([&] { return ENTITY::IS_ENTITY_DEAD(e); }, 0) != 0;
}
bool guardedThere(Entity e) {
    return e.valid() && guardedInt([&] { return ENTITY::DOES_ENTITY_EXIST(e); }, 0) != 0;
}
uint64_t personModel(Ped p) {
    uint64_t m = modelOf(p);
    return m ? m : modelKeyOf(p);
}
bool byOthers(Ped p) {
    for (auto& [k, t] : g_theirs)
        if (t.given && t.state != held::FREE && t.ped == p) return true;
    return false;
}
bool byUs(Ped p, uint64_t now) {
    for (auto& m : g_held)
        if (m.ped == p) return now - m.say.aimedAt < held::kAimedMs;
    return false;
}
Mine* mineOf(Ped p) {
    for (auto& m : g_held)
        if (m.ped == p) return &m;
    if (g_held.size() >= 8) return nullptr;
    static uint16_t token = 0;
    Mine m;
    m.ped = p, m.token = ++token, m.model = personModel(p);
    g_held.push_back(m);
    return &g_held.back();
}
void weHold(Ped p, uint64_t now) {
    if (Mine* m = mineOf(p)) m->say.aimedAt = now;
}
// Hit or shot (people.h): whether they run or hit back is told too.
void weTouch(Ped p, uint64_t now) {
    if (Mine* m = mineOf(p)) m->say.touchedAt = now;
}
// Tells the others whom we hold, while it lasts.
void sayHeld(uint64_t now) {
    static uint64_t next = 0;
    if (now < next) return;
    next = now + 250;
    for (size_t i = 0; i < g_held.size();) {
        Mine& m = g_held[i];
        bool there = guardedThere(m.ped), dead = there && guardedDead(m.ped);
        bool ours = there && !dead && !byOthers(m.ped);  // what they do is our doing
        auto yes = [&](auto f) { return ours && guardedInt(f, 0) != 0; };
        uint8_t is = held::stateOf(m.say, dead, ours && guardedGives(m.ped),
                                   yes([&] { return PED::IS_PED_IN_COMBAT(m.ped, PLAYER::PLAYER_PED_ID()); }),
                                   yes([&] { return PED::IS_PED_FLEEING(m.ped); }), !there || g_inside != 1, now);
        if (held::say(m.say, is, now)) {
            Vector3 at = there ? ENTITY::GET_ENTITY_COORDS(m.ped, FALSE) : Vector3{};
            std::vector<uint8_t> b(24);
            b[0] = ACT_HOLD;
            b[1] = m.say.said;
            std::memcpy(&b[2], &m.token, 2);
            std::memcpy(&b[4], &m.model, 8);
            float xyz[3] = {at.x, at.y, at.z};
            std::memcpy(&b[12], xyz, 12);
            sendBlob(11, b);
            static uint8_t said = 255;
            static uint16_t of = 0;
            if (said != m.say.said || of != m.token)
                logf("heist: held: our person %u (0x%016llX) at %.1f %.1f %.1f: %s", m.token, (unsigned long long)m.model, at.x, at.y, at.z,
                     stateName(m.say.said));
            said = m.say.said, of = m.token;
        }
        if (held::over(m.say, now)) g_held.erase(g_held.begin() + static_cast<ptrdiff_t>(i));
        else ++i;
    }
}

bool guardedGiveUp(Ped p, Entity to, held::What how) {
    __try {
        // Who, towards whom, then an int and five switches: 0, as ReVIved-MP found to work in this build.
        if (how == held::GIVE_UP) TASK::_TASK_INTIMIDATED_2(p, to, 0, FALSE, FALSE, FALSE, FALSE, FALSE);
        else TASK::TASK_HANDS_UP(p, 4500, to, -1, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedFall(Ped p) {
    __try { ENTITY::SET_ENTITY_HEALTH(p, 0, Entity{}, FALSE, FALSE); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
enum Scared { COWER, RUN, FIGHT };
bool guardedScared(Ped p, Entity of, Scared how, int ms) {
    __try {
        if (how == COWER) TASK::TASK_COWER(p, ms, of, 0);
        else if (how == RUN) TASK::TASK_FLEE_PED(p, of, 0, 0);
        else TASK::TASK_COMBAT_PED(p, of, 0, 16, 0, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedLetGo(Ped p) {
    __try { TASK::CLEAR_PED_TASKS(p, FALSE, FALSE); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The game's own people round us: no players' copies.
std::vector<Ped> peopleHere(Ped me) {
    Ped around[96];
    int n = guardedNearbyPeds(me, around, 96);
    std::vector<Ped> out;
    for (int i = 0; i < n; ++i) {
        Ped p = around[i];
        bool copy = p == me;
        for (auto& [id, rm] : g_remotes) copy = copy || (rm.spawned && rm.ped == p);
        if (!copy && guardedThere(p) && guardedInt([&] { return PED::IS_PED_HUMAN(p); }, 0)) out.push_back(p);
    }
    return out;
}
void removeStandIn(Ped p) {
    if (!guardedThere(p)) return;
    Remote gone;
    gone.kind = ENTITY_PED, gone.ped = p, gone.spawned = true;
    deletePed(gone);
}
bool inStore(Ped me, const Theirs& t, uint64_t now) {
    if (g_inside != 1 || !guardedThere(me) || now < t.heardAt || !t.model || t.ped.valid()) return false;
    Vector3 here = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    Vector3 at = vec(t.at[0], t.at[1], t.at[2]);
    float d = std::hypot(here.x - at.x, here.y - at.y);
    return d <= 20.f && held::canStandIn(t.state, now - t.heardAt, d, here.z - at.z, guardedInterior(here), guardedInterior(at));
}
// Only the spawn script can wait for a model. Never keep an iterator across that wait.
bool makeStandIn(Ped me, uint64_t now) {
    if (g_inside != 1 || g_theirs.empty()) return false;
    int copies = 0;
    for (const auto& entry : g_theirs) copies += entry.second.copy;
    if (copies >= 4) return false;
    uint32_t key = 0;
    Theirs request;
    for (auto& [k, t] : g_theirs) {
        if (t.tried || !t.missingAt || now < t.missingAt + 750 || !inStore(me, t, now)) continue;
        t.tried = true;
        if (badModel(t.model) || !nativeExists(0x292E82253C0F6216ull) ||
            !guardedInt([&] { return vh::invoke<BOOL>(0x292E82253C0F6216ull, t.model); }, 0)) {
            logf("heist: held: cannot verify person model %016llX", (unsigned long long)t.model);
            continue;
        }
        key = k;
        request = t;
        break;
    }
    if (!request.model) return false;
    int session = g_myId;
    Ped made;
    if (!spawnPed(request.model, vec(request.at[0], request.at[1], request.at[2]), 0.f, &made) || !made.valid()) {
        logf("heist: held: temporary person %u could not load", key);
        return true;
    }
    auto f = g_theirs.find(key);
    if (g_myId != session || !(PLAYER::PLAYER_PED_ID() == me) || f == g_theirs.end() ||
        f->second.firstAt != request.firstAt || !inStore(me, f->second, nowMs()) ||
        gap(request.at, f->second.at) > 2.f || !guardedInt([&] { return PED::IS_PED_HUMAN(made); }, 0)) {
        removeStandIn(made);
        return true;
    }
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
    PED::SET_PED_CAN_RAGDOLL(made, FALSE);
    PED::SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT(made, FALSE);
    f->second.ped = made;
    f->second.copy = true;
    logf("heist: held: made temporary person %u for a missing match", key);
    return true;
}
// Whom the others hold gives up here too.
void showHeld(Ped me, uint64_t now) {
    static uint64_t next = 0;
    if (now < next) return;
    next = now + 250;
    for (auto it = g_theirs.begin(); it != g_theirs.end();) {
        Theirs& t = it->second;
        uint16_t by = static_cast<uint16_t>(it->first >> 16), token = static_cast<uint16_t>(it->first);
        uint64_t silent = now > t.heardAt ? now - t.heardAt : 0;
        if (t.state != held::DEAD && silent >= held::kSilentMs) t.state = held::FREE;
        bool there = guardedThere(t.ped);
        if ((t.copy && g_inside != 1) || held::expired(t.state, silent, t.deathApplied, t.copy)) {
            if (t.copy) removeStandIn(t.ped);
            // Their hands would stay up for good: scared for a while instead, which ends by itself.
            if (!t.copy && t.state == held::FREE && t.shown == held::HELD && there && !guardedDead(t.ped) && !byUs(t.ped, now))
                logf("heist: held: ours for player %u's %u: nobody holds them now, scared for 10 s%s", by, token,
                     guardedScared(t.ped, me, COWER, 10000) ? "" : " (refused)");
            it = g_theirs.erase(it);
            continue;
        }
        ++it;
        if (g_inside != 1 || t.deathApplied) continue;
        if (!there) {
            t.ped = Ped{};
            t.given = t.gaveUp = t.copy = false;
            t.shown = held::FREE;
            t.how = held::Theirs{};
            std::vector<Ped> who = peopleHere(me);
            std::vector<held::Person> all;
            for (Ped p : who) {
                held::Person o;
                Vector3 at = ENTITY::GET_ENTITY_COORDS(p, FALSE);
                o.model = personModel(p), o.at[0] = at.x, o.at[1] = at.y, o.at[2] = at.z;
                o.taken = guardedDead(p);
                for (auto& [k, x] : g_theirs) o.taken = o.taken || (x.ped.valid() && x.ped == p);
                all.push_back(o);
            }
            int i = held::pick(all, t.model, t.at);
            if (i < 0) {
                if (!t.saidNone) logf("heist: held: player %u (%s) holds 0x%016llX at %.1f %.1f %.1f: none of our %zu people here fits", by,
                                      nameOfRemote(by).c_str(), (unsigned long long)t.model, t.at[0], t.at[1], t.at[2], who.size());
                t.saidNone = true;
                if (!t.missingAt) t.missingAt = now;
                continue;
            }
            t.missingAt = 0;
            t.ped = who[i];
            logf("heist: held: player %u (%s) holds 0x%016llX: ours is 0x%016llX, %.1f m from there (%zu people here)", by, nameOfRemote(by).c_str(),
                 (unsigned long long)t.model, (unsigned long long)all[i].model, std::hypot(all[i].at[0] - t.at[0], all[i].at[1] - t.at[1]), who.size());
        }
        if (t.state == held::DEAD) {
            t.deathApplied = guardedDead(t.ped);
            if (!t.deathApplied && (t.shown != held::DEAD || now >= t.shownAt + 1000)) {
                t.shown = held::DEAD, t.shownAt = now;
                logf("heist: held: requested fall%s", guardedFall(t.ped) ? "" : " (refused)");
            }
            continue;
        }
        if (guardedDead(t.ped)) continue;  // ours is, theirs is not: as it is
        bool gives = guardedGives(t.ped);
        if (gives && t.given && !t.gaveUp) {
            t.gaveUp = true;
            logf("heist: held: ours gives up too, %llu ms after we heard (try %d)", (unsigned long long)(now - t.firstAt), t.how.tries);
        }
        if (byUs(t.ped, now)) continue;  // we hold them ourselves: the game does it
        auto holder = g_remotes.find(by);
        Entity of = holder != g_remotes.end() && holder->second.spawned && guardedThere(holder->second.ped) ? Entity(holder->second.ped) : Entity(me);
        if (t.state != held::HELD) {
            // As in the holder's game: scared (given again before it runs out), running, fighting back.
            if (t.shown == t.state && (t.state != held::COWERS || now - t.shownAt < 15000)) continue;
            if (t.shown != t.state) logf("heist: held: ours is %s now", stateName(t.state));
            t.shown = t.state, t.shownAt = now, t.given = true;
            t.how = held::Theirs{};
            if (!guardedScared(t.ped, of, t.state == held::COWERS ? COWER : t.state == held::FLEES ? RUN : FIGHT, 16000))
                logf("heist: held: that order CRASHED (guarded)");
            continue;
        }
        t.shown = held::HELD;
        held::What w = held::next(t.how, gives, now);
        if (w == held::NOTHING) continue;
        bool ok = guardedGiveUp(t.ped, of, w);
        t.given = true;
        if (t.how.tries <= 4) logf("heist: held: ours is told to %s (try %d)%s", w == held::GIVE_UP ? "give up" : "put their hands up", t.how.tries, ok ? "" : ": CRASHED (guarded)");
    }
}

// A gun held on one of the game's own people for a moment.
void threats(Ped me, uint64_t now) {
    static uint64_t since = 0, said = 0;
    Entity t;
    bool on = guardedMyAimTarget(t) && guardedIsGun(guardedWeapon(me)) && guardedInt([&] { return PED::IS_PED_HUMAN(t); }, 0);
    for (auto& [id, rm] : g_remotes) on = on && !(rm.spawned && rm.ped == t);
    if (on) {
        Vector3 a = ENTITY::GET_ENTITY_COORDS(me, FALSE), b = ENTITY::GET_ENTITY_COORDS(t, FALSE);
        on = far2(a, b.x, b.y) < 15.0f && std::fabs(a.z - b.z) < 3.0f;
    }
    if (!on) { since = 0; return; }
    if (!since) since = now;
    if (now - since < 400) return;
    weHold(t, now);
    if (now - said < 5000) return;
    said = now;
    if (g_view.role != ROLE_ROBBER) logf("heist: we hold a gun on someone in here");
    act(ACT_THREATEN);
}

// What we took and have not said yet; it waits a moment for the rest of it, unless `all` (we are leaving).
int g_gain = 0;
uint64_t g_gainAt = 0;
void sayTaken(uint64_t now, bool all) {
    if (g_gain && !all && now - g_gainAt <= 800) return;
    uint32_t dollars = static_cast<uint32_t>(g_gain);
    g_gain = 0;
    // Cash can come from elsewhere too (a sale, a reward): not a theft unless something went with it.
    if (dollars && g_lost.empty() && g_view.role != ROLE_ROBBER) {
        logf("heist: $%u came from nothing in here: no theft", dollars);
        return;
    }
    // One unconfirmed loss at the front must not hold up later confirmed ones.
    auto end = std::partition(g_lost.begin(), g_lost.end(), [&](const Spot& s) {
        return worldsync::reportLoss(now - s.when, s.misses, dollars != 0);
    });
    size_t n = std::min<size_t>(32, static_cast<size_t>(end - g_lost.begin()));
    if (!dollars && !n) return;
    std::vector<uint8_t> b(6 + n * 20);
    b[0] = ACT_TAKE;
    std::memcpy(&b[1], &dollars, 4);
    b[5] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < n; ++i) {
        std::memcpy(&b[6 + i * 20], &g_lost[i].model, 8);
        std::memcpy(&b[14 + i * 20], g_lost[i].at, 12);
    }
    logf("heist: reporting $%u and %zu removed objects", dollars, n);
    sendBlob(11, b);
    g_lost.erase(g_lost.begin(), g_lost.begin() + n);
}

// What went from within reach while we stood still, and whether our cash went up with it. Only the cash makes it a
// theft: in the recording half of what "went" was not taken by us at all.
bool sampling = false;
void takings(Ped me, uint64_t now) {
    static uint64_t next = 0, whose = 0;
    static std::map<uintptr_t, Spot> were;
    static float was[3] = {};
    static int had = -1;
    if (sampling && now < next) return;
    if (!sampling || now - next > 2000 || me.b != whose) {
        were.clear();
        had = -1;
        g_lost.clear();
        g_gain = 0;
    }
    sampling = true;
    next = now + 200;
    Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float at[3] = {mp.x, mp.y, mp.z};
    bool still = gap(at, was) < 0.3f;
    std::memcpy(was, at, sizeof was);
    std::map<uintptr_t, Spot> are;
    for (uintptr_t e : poolEntries(4, 16384)) {
        Spot s{0, {}, now};
        if (entityAt(e, s.at) && gap(s.at, at) < 3.0f && (s.model = entityKey(e)) != 0) are[e] = s;
    }
    auto reappeared = [&](const Spot& s) {
        return std::any_of(are.begin(), are.end(), [&](const auto& item) { return same(item.second, s); });
    };
    g_lost.erase(std::remove_if(g_lost.begin(), g_lost.end(), [&](const Spot& s) {
        return reappeared(s) || (!g_gain && now - s.when > 4000) ||
               std::any_of(g_gone.begin(), g_gone.end(), [&](const Spot& o) { return same(o, s); });
    }), g_lost.end());
    for (auto& s : g_lost) if (gap(s.at, at) < 2.7f) ++s.misses;
    for (auto& [e, s] : were) {
        if (are.count(e) || !still || gap(s.at, at) > 1.7f) continue;
        if (reappeared(s) || std::any_of(g_lost.begin(), g_lost.end(), [&](const Spot& o) { return same(o, s); })) continue;
        if (std::any_of(g_gone.begin(), g_gone.end(), [&](const Spot& o) { return same(o, s); })) continue;  // hidden, not taken
        s.when = now;
        s.misses = 1;
        g_lost.push_back(s);
        logf("heist: 0x%016llX went from %.2f %.2f %.2f, within reach", (unsigned long long)s.model, s.at[0], s.at[1], s.at[2]);
    }
    were.swap(are);

    int has = wallet(me);
    if (me.b != whose || has < 0) whose = me.b, had = -1;  // another character's pockets
    if (has != had) {
        logf("heist: our cash in the game: %d -> %d", had, has);
        if (had >= 0 && has > had) g_gain += has - had, g_gainAt = now;
        had = has;
    }
    // A zero or unreadable wallet is no evidence of a payout.
    sayTaken(now, false);
}

bool guardedRaise(Ped me, int stars) {
    __try { PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(me, stars); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The game's own wanted level: the server hears of every change, and the police stay off outside of a robbery.
void stars(Ped me, uint64_t now) {
    static uint64_t next = 0, carAt = 0;
    if (now < next) return;
    next = now + 200;
    int level = guardedInt([&] { return PLAYER::GET_PLAYER_WANTED_LEVEL(me); }, -1);
    if (level >= 0) g_stars = std::min(level, 6);
    bool eligible = g_view.role != ROLE_COP && !(g_view.flags & VF_CUFFED);
    bool law = g_pursuit.update(now, eligible, g_view.role == ROLE_ROBBER || g_inside == 1, g_stars);
    if (law != g_law) logf("heist: the game's police are %s (role %d phase %d flags %02x inside %d wanted %d)",
                           law ? "on" : "off", g_view.role, g_view.phase, g_view.flags, g_inside, level);
    g_law = law;
    if (level < 0) return;  // a failed read is not a report of zero stars
    sharedstars::see(g_shared, g_stars);
    if (g_view.role != ROLE_ROBBER) g_shared.want = 0;  // out of it
    if (sharedstars::raise(g_shared, g_law, now))
        logf("heist: the police come for us too: up to %d stars (try %d)%s", g_shared.want, g_shared.tries,
             guardedRaise(me, g_shared.want) ? "" : ": CRASHED (guarded)");
    if (g_stars != g_starsSaid || g_shared.earned != g_earnedSaid) {
        logf("heist: wanted level %d -> %d, %d of it our own doing", g_starsSaid, g_stars, g_shared.earned);
        g_starsSaid = g_stars, g_earnedSaid = g_shared.earned;
        sendBlob(11, {ACT_WANTED, static_cast<uint8_t>(g_stars), static_cast<uint8_t>(g_shared.earned)});
    }
    // The police's own car, for the players' police: the first one seen while they are after us.
    if (!g_stars || g_view.policeModel || now - carAt < 1000) return;
    carAt = now;
    Ped around[48];
    int n = guardedNearbyPeds(me, around, 48);
    for (int i = 0; i < n; ++i) {
        constexpr uint32_t kCop = 0xA49E591C;  // joaat("COP"), seen in the recording
        if (static_cast<uint32_t>(guardedInt([&] { return static_cast<int>(PED::GET_PED_RELATIONSHIP_GROUP_HASH(around[i])); }, 0)) != kCop) continue;
        Entity car;
        guardedInt([&] { car = PED::GET_VEHICLE_PED_IS_USING(around[i], FALSE); return 0; }, 0);
        if (!car.valid()) continue;
        uint64_t model = modelOf(car);
        // The game has no "is a car": one near our own height is no helicopter.
        if (!model || std::fabs(ENTITY::GET_ENTITY_COORDS(car, FALSE).z - ENTITY::GET_ENTITY_COORDS(me, FALSE).z) > 6.0f) continue;
        logf("heist: the police drive 0x%016llX", (unsigned long long)model);
        std::vector<uint8_t> b(9);
        b[0] = ACT_POLICE_CAR;
        std::memcpy(&b[1], &model, 8);
        sendBlob(11, b);
        carAt = now + 10000;
        return;
    }
}

// Every frame, before anything is drawn.
void step(Ped me, uint64_t now) {
    static bool keyReg = false;
    if (!keyReg) { keyboardHandlerRegister(onKey); keyReg = true; }
    if (g_myId != g_joinedAs) {
        g_joinedAs = g_myId;
        g_view = View{};
        g_inside = -1;
        g_patrolAsk = false;
        g_pursuit = {};
        g_law = false;
        g_starsSaid = g_earnedSaid = 0;
        g_held.clear();
        sampling = false;
        g_lost.clear();
        g_gain = 0;
        for (const auto& s : g_gone) guardedHide(s, false);
        g_gone.clear();
        for (const auto& entry : g_theirs) if (entry.second.copy) removeStandIn(entry.second.ped);
        g_theirs.clear();
        if (g_myId >= 0) act(ACT_HELLO);
    }
    if (g_myId < 0 || !me.valid()) return;
    if (now - g_insideLook >= 500) {
        g_insideLook = now;
        int in = guardedInterior(ENTITY::GET_ENTITY_COORDS(me, FALSE)) ? 1 : 0;
        if (in != g_inside) {
            if (!in && sampling) {
                sayTaken(now, true);
                sampling = false;
            }
            g_inside = in;
            logf("heist: we are %s a building", in ? "in" : "out of");
            if (in) logf("heist: %zu of the game's people round here", peopleHere(me).size());
            act(ACT_INSIDE, static_cast<uint8_t>(in));
        }
    }
    bool inCar = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
    stars(me, now);
    if (g_inside == 1 && !inCar && g_view.role != ROLE_COP && !(g_view.flags & VF_CUFFED) && !ENTITY::IS_ENTITY_DEAD(me)) {
        threats(me, now);
        takings(me, now);
    } else if (sampling) {
        sayTaken(now, true);
        sampling = false;
    }
    sayHeld(now);
    showHeld(me, now);
    while (!g_gone.empty() && now > g_gone.front().when + kGoneMs) {  // the store has stocked up
        guardedHide(g_gone.front(), false);
        g_gone.erase(g_gone.begin());
    }
    uint8_t right = 0, left = 0;
    if (g_view.role == ROLE_COP) {
        bool carNear = g_patrol.valid() && ENTITY::DOES_ENTITY_EXIST(g_patrol) &&
                       far2(ENTITY::GET_ENTITY_COORDS(me, FALSE), ENTITY::GET_ENTITY_COORDS(g_patrol, FALSE).x,
                            ENTITY::GET_ENTITY_COORDS(g_patrol, FALSE).y) < 40.0f;
        if (!inCar && !carNear && !g_patrolAsk && g_inside != 1) right = kPatrol;
        if (!inCar && !g_view.suspect) left = ACT_QUIT;
    } else if (g_view.role == ROLE_CIV && !(g_view.flags & VF_CUFFED)) {
        if (g_view.flags & VF_OFFER) right = ACT_HELP, left = ACT_COP;
    }
    if (ui::g_menuOpen || ui::g_typing) right = left = 0;
    if (csync::g_revivePrompt) right = 0;
    if (right || left) blockGameInput(VH_BLOCK_PAD_LR);
    hold(g_right, right, now);
    hold(g_left, left, now);

    if (g_patrolAsk) {
        if (g_view.role == ROLE_COP && inCar) g_patrolAsk = false;  // we have one
        else if (g_view.role == ROLE_COP && g_inside == 0) {
            g_patrolAsk = false;
            patrolCar(me);
        }
    }
    if ((g_view.flags & VF_CUFFED) && now - g_cuffedSeen > 20000) {
        g_cuffedSeen = now;
        if (!inCar) logf("heist: arrested: hands up%s", guardedHandsUp(me, 7000) ? "" : " (refused)");
    }
}

std::string dollars(uint32_t n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
    return "$" + s;
}

const char* label(uint8_t does) {
    switch (does) {
        case ACT_HELP: return "HELP THEM ROB";
        case ACT_COP: return "RESPOND AS POLICE";
        case ACT_QUIT: return "GO OFF DUTY";
        case kPatrol: return "GET A PATROL CAR";
        default: return "";
    }
}

// After ui::draw, which starts the kit's frame.
void draw(Ped me, uint64_t now) {
    if (g_myId < 0 || !me.valid()) return;
    const View& v = g_view;
    kit::HeistView h;
    bool offer = v.flags & VF_OFFER;
    if (v.role == ROLE_ROBBER) {
        h.colour = v.phase == PHASE_GETAWAY ? kit::kSunset : kit::kLime;
        h.head = v.phase == PHASE_GETAWAY ? "GET AWAY" : "ROBBERY";
        h.right = dollars(v.take);
        bool away = v.phase == PHASE_GETAWAY;
        if (away) h.bar = v.progress / 100.0f;
        if (v.flags & VF_SAFE) h.line = v.title.empty() ? "You lost them" : "You lost them: waiting for " + v.title;
        else if (away && (v.flags & VF_DROP)) h.line = g_stars || (v.flags & VF_HEAT) ? "Lose the police, then the drop-off" : "Get to the drop-off and stay there";
        else if (away && (v.flags & VF_PLACE)) h.line = "Your partner's cash is on the ground: get it";
        else if (g_stars) h.line = away ? "Lose the police" : "The police are coming";
        else if (v.flags & VF_HEAT) h.line = away ? "Police are close: lose them" : "Police are outside!";
        else if (away) h.line = v.progress ? "Stay out of sight" : "Get far away before they come";
        else h.line = v.take ? "Get the rest, or get out" : "Hold them up and empty the registers";
        if (v.crew > 1 && v.take && !(v.flags & VF_SAFE)) h.right += "  you: " + dollars(v.carry);
    } else if (v.role == ROLE_COP) {
        h.colour = kPolice;
        h.head = "POLICE";
        h.right = dollars(v.cash);
        if (v.suspect) {
            h.line = v.flags & VF_HEAT ? "Arresting " + v.title + ": stay close"
                     : v.phase == PHASE_GETAWAY ? v.title + " is on the run: catch them"
                                                : v.title + " is robbing a store: go there";
            h.bar = v.progress / 100.0f;
            if (v.carry) h.right = "carries " + dollars(v.carry);
        } else {
            h.line = g_patrolAsk ? "Go outside: your car waits there" : "On duty: no robberies now";
        }
    } else if (v.phase == PHASE_PREP) {  // a staged heist of our crew: what to do next
        h.colour = kit::kLime;
        h.head = "HEIST";
        h.line = v.title;
    } else if (offer) {
        h.colour = kit::kWarn;
        h.head = "ROBBERY IN PROGRESS";
        h.line = v.title;
        if (v.take) h.right = dollars(v.take);
    } else if (g_cashAt && now - g_cashAt < 8000 && v.cash) {
        h.colour = kit::kOk;
        h.head = "YOUR MONEY";
        h.right = dollars(v.cash);
    }
    if (g_cfg.heistPanel && !h.head.empty()) kit::heistPanel(h);

    // Where to go: the store, or the suspect (their own ped when it is here: smoother than what the server says).
    if (v.flags & VF_PLACE) {
        Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        Vector3 to = vec(v.at[0], v.at[1], v.at[2] + 1.6f);
        if (v.suspect) {
            auto f = g_remotes.find(v.suspect);
            if (f != g_remotes.end() && f->second.spawned && ENTITY::DOES_ENTITY_EXIST(f->second.ped)) {
                Vector3 p = ENTITY::GET_ENTITY_COORDS(f->second.ped, FALSE);
                if (far2(p, v.at[0], v.at[1]) < 60.0f) to = vec(p.x, p.y, p.z + 1.6f);
            }
        }
        float dist = far2(mine, to.x, to.y);
        if (dist > 12.0f || v.role == ROLE_COP) {
            float sx = 0, sy = 0;
            int side = 0;
            if (!worldToScreen(to, sx, sy)) {  // not in view: on the side it is on
                Vector3 cam, rot;
                float fov;
                camNow(cam, rot, fov);
                side = (to.x - cam.x) * std::cos(rot.z) + (to.y - cam.y) * std::sin(rot.z) >= 0 ? 1 : -1;
            }
            kit::heistMark(sx, sy, side, kit::metres(dist), h.colour);
        }
    }
    float y = 0;
    for (const Button* p : {&g_right, &g_left}) {
        if (!p->does) continue;
        float f = p->down && !p->done ? std::min(1.0f, (now - p->since) / static_cast<float>(kHoldMs)) : 0.0f;
        y = kit::heistPrompt(y, p == &g_right ? "HOLD D-PAD RIGHT" : "HOLD D-PAD LEFT", label(p->does), f, p->does == ACT_COP || p->does == kPatrol ? kPolice : kit::kLime);
    }
}

}  // namespace heist
