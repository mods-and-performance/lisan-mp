// PvP in the game: copies of other players that can be aimed at and hurt (copy_target), our hits on them sent and
// the others' hits on us taken (damage_sync), and dead players' copies staying down until respawn (death_sync).
// The decisions that need no game are in combat.h (combat_test.exe).
// Included by vimp.cpp inside its anonymous namespace, after people.h and population.h. Log lines start "pvp:",
// "combat:" and "death:".
//
// Ported from bcortezf/VI-MP (origin/main client/combatsync.h, GPL-3.0-or-later), which builds on gecko-vimp
// (https://github.com/Geckomacabre/vimp, commit c4a47fe, GPL-3.0-or-later), ReVIved-MP
// (https://github.com/ReVIvedMP/ReVIved-MP, commit 60ea182, GPL-3.0-or-later), elaaabozak's VI-MP
// (https://github.com/elaaabozak/VI-MP, commit 6a80b04, GPL-3.0-or-later), and Cookie Trainer
// (https://github.com/sn7d/Cookie-Trainer, commit 4dc049c, MIT).
#pragma once

namespace csync {

constexpr uint8_t KIND_HELLO_COMBAT = 16, KIND_HIT = 17, KIND_HURT = 18;
constexpr uint8_t PVP_OFF = 0, PVP_OPT_IN = 1, PVP_ON = 2, PVP_TEAMS = 3;
constexpr uint64_t kCivilians = 0xFFFFFFFFE884F9B9ull;  // joaat "CIV"
constexpr Hash kNoWeapon = 0x4C9EF866;
constexpr uint32_t kUnarmed = 0x5595784Fu;

struct PartFn {
    uint32_t rva;
    uint8_t head[16];
    const char* what;
};
constexpr PartFn kHealthPart{
    0x5049640,
    {0xB8, 0x11, 0x05, 0x00, 0x00, 0x48, 0x8D, 0x15, 0x64, 0x5D, 0xB7, 0x05, 0xC4, 0xE2, 0x78, 0xF7},
    "health part"};
constexpr PartFn kDamagePart{
    0x4F03110,
    {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00, 0x75, 0x23, 0x81, 0xE1},
    "damage part"};

bool g_srv = false;
uint8_t g_rule = PVP_OFF;
bool g_said = false;
bool g_helloSent = false;  // KIND_HELLO_COMBAT went to this session's server
int g_lookups = -1;  // -1 unchecked, 0 mismatched build, 1 verified
uintptr_t g_base = 0;

struct Track {
    Ped ped;
    combat::HealthTrack health;
    int tamed = -1;  // -1 not yet, 0 invincible, 1 damageable, 2 made mortal for owner's death
    Ped killedPed;
    bool wasInVeh = false;
    int maxSet = 0;  // verified on a subsequent frame
    int pendingMax = 0;
    uint64_t retryMaxAt = 0;
    uint32_t maxAttempts = 0;
    bool maxReverted = false;
};
std::map<uint16_t, Track> g_tracks;

Track& track(uint16_t id, Ped ped) {
    Track& t = g_tracks[id];
    if (!(t.ped == ped)) t = Track{ped, {}, -1, {}, false};
    return t;
}
combat::Blame g_blame;
combat::HurtCheck g_hurt;
int g_hurtSinceGuard = 0;
struct Counts {
    uint32_t hits = 0, damage = 0, hurts = 0, hurtSet = 0, noPart = 0, unheld = 0, tamed = 0, killed = 0, respawned = 0,
             underMin = 0, unconfirmed = 0, copyHitsUndone = 0;
} g_n;
constexpr uint64_t kRespawnMs = 1500;
bool g_deathSaid = false;

inline bool pvpOn() { return g_srv && g_rule != PVP_OFF; }
inline uint8_t pvpRule() { return g_rule; }
inline bool serverReady() { return g_srv; }

inline const char* ruleName(uint8_t r) {
    switch (r) {
    case PVP_OFF: return "off";
    case PVP_OPT_IN: return "opt-in";
    case PVP_ON: return "on";
    case PVP_TEAMS: return "teams";
    default: return "?";
    }
}

inline bool often(uint32_t n) { return n <= 8 || (n & (n - 1)) == 0; }

bool headOk(const PartFn& f) {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(g_base + f.rva), f.head, sizeof f.head) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool lookupsOk() {
    if (g_lookups >= 0) return g_lookups == 1;
    g_base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!g_base) {
        g_lookups = 0;
        logf("combat: no game image: copies' damage and health are left alone");
        return false;
    }
    for (const PartFn* f : {&kHealthPart, &kDamagePart}) {
        if (!headOk(*f)) {
            g_lookups = 0;
            logf("combat: %s lookup at +0x%X does not match build 1.0.2.1: copies' damage and health left alone", f->what, f->rva);
            return false;
        }
    }
    g_lookups = 1;
    return true;
}

bool hasPart(Ped p, const PartFn& f) {
    if (!lookupsOk()) return false;
    uintptr_t e = resolveEntity(&p);
    uint32_t id = 0;
    if (!e || !readU32(e + 0x9C, id) || (id & 0x3E0000) != 0x60000) return false;
    using Fn = uint64_t (*)(uint32_t);
    __try {
        return reinterpret_cast<Fn>(g_base + f.rva)(id) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool hasHealth(Ped p) { return hasPart(p, kHealthPart); }
bool hasDamage(Ped p) { return hasPart(p, kDamagePart); }

uint32_t normWeapon(uint64_t w) {
    uint32_t lo = static_cast<uint32_t>(w & 0xFFFFFFFFull);
    return lo == 0xA2719263u ? kUnarmed : lo;
}

struct HealthReadback {
    int ped = -1, entity = -1, health = -1;
    bool holds(int target) const { return ped >= target && entity >= target; }
};

HealthReadback readCopyHealth(Ped p) {
    HealthReadback r;
    __try { r.ped = PED::GET_PED_MAX_HEALTH(p); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { r.entity = ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try { r.health = ENTITY::GET_ENTITY_HEALTH(p); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return r;
}

void raiseMaxHealth(Track& t, uint16_t id, int target, uint64_t now) {
    auto sample = [&](const char* phase, int want) {
        auto r = readCopyHealth(t.ped);
        if (often(t.maxAttempts))
            logf("combat: player %u max attempt %u %s target=%d pedMax=%d entityMax=%d health=%d",
                 id, t.maxAttempts, phase, want, r.ped, r.entity, r.health);
        return r;
    };
    if (t.pendingMax) {
        auto next = sample("next frame", t.pendingMax);
        t.maxReverted = !next.holds(t.pendingMax);
        t.maxSet = t.maxReverted ? 0 : t.pendingMax;
        t.pendingMax = 0;
    }
    if (target <= t.maxSet || now < t.retryMaxAt) return;
    t.retryMaxAt = now + 500;
    t.pendingMax = target;
    ++t.maxAttempts;
    auto before = sample("before", target);
    if (!before.holds(target)) {
        if (before.ped < target) {
            __try { PED::SET_PED_MAX_HEALTH(t.ped, target); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        auto after = sample("after PED", target);
        // A PED write can also appear to work and revert one frame later.
        if (!after.holds(target) || t.maxReverted) {
            __try { ENTITY::SET_ENTITY_MAX_HEALTH(t.ped, std::max(target, after.entity)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            sample("after ENTITY", target);
        }
    }
}

void setHealth(Ped p, int h, Entity killer) {
    __try {
        ENTITY::SET_ENTITY_HEALTH(p, std::max(0, h), killer, TRUE, TRUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// D1: player copies join the civilian relationship group (so they can be aimed at) and are damageable while PvP is on.
void tame(uint16_t id, Remote& rm) {
    if (!g_cfg.copyTarget || id == kMirrorId || rm.crowd || rm.kind != ENTITY_PLAYER || !rm.spawned) return;
    if (!ENTITY::DOES_ENTITY_EXIST(rm.ped)) return;
    int want = pvpOn() ? 1 : 0;
    Track& t = track(id, rm.ped);
    if (t.tamed == want) return;
    if (t.tamed < 0) PED::SET_PED_RELATIONSHIP_GROUP_HASH(rm.ped, static_cast<Hash>(kCivilians));
    if (want) {
        ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, FALSE);
        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(rm.ped, TRUE);
        ENTITY::SET_ENTITY_PROOFS(rm.ped, 0, FALSE);
    } else {
        ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, TRUE);
    }
    t.tamed = want;
    if (often(++g_n.tamed))
        logf("pvp: player %u (%s): copy in civilians group, %s (%u so far)", id, rm.name.c_str(),
             want ? "can be hurt" : "invincible (PvP off or unknown)", g_n.tamed);
}

#include "downed.h"
#include "carry.h"

void leaveCombat() {
    leaveDown();
    leaveCarry();
}

void hello() {
    g_down.clear();
    g_help = 0;
    leaveCarry();
    sendBlob(KIND_DOWNED, {});
    sendBlob(KIND_CARRY, {});
    g_srv = false;
    g_rule = PVP_OFF;
    g_tracks.clear();
    g_hurt = combat::HurtCheck{};
    if (!g_said) {
        g_said = true;
        logf("pvp: copy_target %d, damage_sync %d, death_sync %d, damage_by_me %d, hurt_apply %d",
             (int)g_cfg.copyTarget, (int)g_cfg.damageSync, (int)g_cfg.deathSync, g_cfg.damageByMe, g_cfg.hurtApply);
    }
    g_helloSent = false;
    if (g_cfg.copyTarget || g_cfg.damageSync) {
        sendBlob(KIND_HELLO_COMBAT, {});
        g_helloSent = true;
    }
}

constexpr uint64_t kPlayPain = 0xFC75A31343651E99ull, kApplyForce = 0xCCC0F63B0EA170A2ull;
bool guardedPain(Ped me) {
    __try {
        vh::invoke<void>(kPlayPain, me, 1, 0.0f, FALSE, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedPush(Ped me, Vector3 force) {
    __try {
        vh::invoke<void>(kApplyForce, me, 1, force, Vector3{}, 0, FALSE, TRUE, TRUE, FALSE, TRUE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void blowFelt(Ped me, Entity by, int dmg) {
    static int pain = -1, push = -1;
    if (g_cfg.meleeReact <= 0) return;
    if (pain < 0) pain = nativeExists(kPlayPain) ? 1 : 0;
    if (push < 0) push = nativeExists(kApplyForce) ? 1 : 0;
    if (pain == 1 && !guardedPain(me)) {
        pain = 0;
        logf("combat: PLAY_PAIN faulted (guarded): disabled");
    }
    if (push != 1 || !by.valid() || PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) return;
    Vector3 a = ENTITY::GET_ENTITY_COORDS(by, FALSE), b = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float dx = b.x - a.x, dy = b.y - a.y, l = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
    float f = dmg >= 40 ? 8.0f : 4.0f;
    Vector3 force{};
    force.x = dx / l * f, force.y = dy / l * f, force.z = f * 0.25f;
    if (!guardedPush(me, force)) {
        push = 0;
        logf("combat: APPLY_FORCE_TO_ENTITY faulted (guarded): disabled");
    }
}

void onHurt(const std::vector<uint8_t>& b, uint64_t now) {
    if (b.size() < 12) return;
    uint16_t from = 0, dmg = 0;
    uint64_t weapon = 0;
    std::memcpy(&from, b.data(), 2);
    std::memcpy(&dmg, b.data() + 2, 2);
    std::memcpy(&weapon, b.data() + 4, 8);
    ++g_n.hurts;
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!g_cfg.damageSync || !me.valid() || ENTITY::IS_ENTITY_DEAD(me)) {
        if (often(g_n.hurts))
            logf("combat: hurt by player %u (%u damage) not taken: %s", from, dmg,
                 g_cfg.damageSync ? "we are dead" : "damage_sync=0");
        return;
    }
    Entity by{};
    auto f = g_remotes.find(from);
    if (f != g_remotes.end() && f->second.spawned && ENTITY::DOES_ENTITY_EXIST(f->second.ped)) by = f->second.ped;
    int before = ENTITY::GET_ENTITY_HEALTH(me);
    if (g_cfg.hurtApply) {
        Hash w = static_cast<Hash>(weapon & 0xFFFFFFFFull);
        __try {
            PED::APPLY_DAMAGE_TO_PED(me, dmg, -1, by, TRUE, w ? w : kNoWeapon);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            setHealth(me, before - dmg, by);
        }
        g_hurt.given(before, dmg, now);
    } else {
        setHealth(me, before - dmg, by);
    }
    g_hurtSinceGuard += dmg;
    uint32_t w32 = normWeapon(weapon);
    bool blow = w32 && combat::isMelee(w32);
    if (blow) blowFelt(me, by, dmg);
    if (often(g_n.hurts))
        logf("combat: hurt by player %u (%s): %u damage, weapon 0x%llX%s, health %d before (%u so far)", from,
             f != g_remotes.end() ? f->second.name.c_str() : "?", dmg, (unsigned long long)weapon,
             blow ? (g_cfg.meleeReact ? " (blow: felt)" : " (blow)") : "", before, g_n.hurts);
}

bool onBlob(uint8_t kind, const std::vector<uint8_t>& b, uint64_t now) {
    if (kind == KIND_DOWNED) { downBlob(b, now); return true; }
    if (kind == KIND_CARRY) { carryBlob(b); return true; }
    if (kind == KIND_HELLO_COMBAT) {
        g_srv = true;
        g_rule = b.empty() ? PVP_ON : b[0];
        logf("pvp: server takes hits; rule is %s: copies %s", ruleName(g_rule),
             !g_cfg.copyTarget ? "left as made (copy_target=0)" : pvpOn() ? "can be hurt" : "stay invincible");
        for (auto& [id, rm] : g_remotes) tame(id, rm);
        return true;
    }
    if (kind == KIND_HURT) {
        onHurt(b, now);
        return true;
    }
    return false;
}

void forget(uint16_t id) { g_tracks.erase(id); }

struct GameCopy : combat::CopyView {
    Ped ped, me;
    Vehicle car;
    bool dmg = false, hp = false;
    bool health(int& h) override {
        h = ENTITY::GET_ENTITY_HEALTH(ped);
        return true;
    }
    bool dead() override { return ENTITY::IS_ENTITY_DEAD(ped) != 0; }
    bool damagedByMe() override { return dmg && me.valid() && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ped, me, TRUE, TRUE); }
    bool damagedByMyCar() override { return dmg && car.valid() && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(ped, car, TRUE, TRUE); }
    void clearDamage() override {
        if (dmg) ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(ped);
    }
    bool setHealth(int h) override {
        if (!hp) return false;
        csync::setHealth(ped, h, Entity{});
        return true;
    }
    bool pos(float out[3]) override {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        out[0] = c.x, out[1] = c.y, out[2] = c.z;
        return true;
    }
};

void noteMe(Ped me, uint64_t now) {
    combat::Me m;
    m.ped = me.valid() && !ENTITY::IS_ENTITY_DEAD(me);
    if (m.ped) {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        m.pos[0] = c.x, m.pos[1] = c.y, m.pos[2] = c.z;
        m.weapon = normWeapon(currentWeapon(me));
        m.inVehicle = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) != 0;
        static uint64_t meleeAt = 0;
        static bool meleeOn = false;
        if (now - meleeAt >= 100) {
            meleeAt = now;
            meleeOn = clothes::safe([&] { return PED::IS_PED_IN_MELEE_COMBAT(me) != 0; }, false);
        }
        m.melee = meleeOn;
        if (PED::IS_PED_SHOOTING(me)) {
            m.shot = true;
            aimPoint(m.to);
            combat::muzzle(m.pos, m.to, m.from);
        }
        if (m.inVehicle) {
            Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
            if (v.valid() && pedInSeat(v, -1) == me) {
                Vector3 vc = ENTITY::GET_ENTITY_COORDS(v, FALSE);
                m.driving = true;
                m.carPos[0] = vc.x, m.carPos[1] = vc.y, m.carPos[2] = vc.z;
                m.carSpeed = ENTITY::GET_ENTITY_SPEED(v);
            }
        }
    }
    g_blame.note(now, m);
}

// Undoes incidental local damage caused by a player's copy or copy's car (their real hits arrive via HURT).
void copyHitGuard(Ped me, uint64_t now) {
    static int lastHp = -1;
    static Ped lastMe{};
    if (!g_cfg.copyHitGuard || !me.valid()) {
        lastHp = -1;
        return;
    }
    if (!(me == lastMe)) {
        lastMe = me;
        lastHp = -1;
    }
    int hp = ENTITY::GET_ENTITY_HEALTH(me);
    bool dead = ENTITY::IS_ENTITY_DEAD(me) != 0;
    int real = g_hurtSinceGuard;
    g_hurtSinceGuard = 0;
    // A server hurt (onHurt) may show in our health a frame or more after it came (APPLY_DAMAGE_TO_PED; g_hurt checks
    // at 300 ms). Counted only on the frame it came, the drop a frame later looked like a copy's doing and was put
    // back, then taken again: health bounced. So what came stays owed for hit_guard_wait and explains drops till then.
    static int owed = 0;
    static uint64_t owedUntil = 0;
    bool explained = real > 0;
    if (g_cfg.hitGuardWaitMs > 0) {
        if (real > 0) owed += real, owedUntil = now + static_cast<uint64_t>(g_cfg.hitGuardWaitMs);
        if (now >= owedUntil) owed = 0;
        int drop = lastHp > 0 ? std::max(0, lastHp - hp) : 0;
        int paid = std::min(drop, owed);
        owed -= paid;
        real = paid;
        explained = explained || paid > 0;
    }
    if (lastHp > 0 && hp < lastHp - real && !dead) {
        for (auto& [id, rm] : g_remotes) {
            if (id == kMirrorId || rm.crowd || !rm.spawned || !ENTITY::DOES_ENTITY_EXIST(rm.ped)) continue;
            if (!ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(me, rm.ped, TRUE, TRUE)) continue;
            int keep = lastHp - real;
            setHealth(me, keep, Entity{});
            ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(me);
            if (often(++g_n.copyHitsUndone))
                logf("combat: %s %u (%s) took %d health locally: restored (%u so far)",
                     rm.kind == ENTITY_VEHICLE ? "car copy" : "player copy", id, rm.name.c_str(), keep - hp, g_n.copyHitsUndone);
            hp = keep;
            break;
        }
    }
    if (explained) ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(me);
    lastHp = dead ? -1 : hp;
}

void step(Ped me, uint64_t now) {
    // Joined with both off, then one turned on in F2: say it now (the server only sends HURTs and the PvP rule
    // to players that said HELLO_COMBAT).
    if (!g_helloSent && g_myId >= 0 && (g_cfg.copyTarget || g_cfg.damageSync)) {
        sendBlob(KIND_HELLO_COMBAT, {});
        g_helloSent = true;
        logf("pvp: turned on in the menu: told the server");
    }
    copyHitGuard(me, now);
    if (me.valid()) {
        int want = g_hurt.due(ENTITY::GET_ENTITY_HEALTH(me), ENTITY::IS_ENTITY_DEAD(me) != 0, now);
        if (want >= 0) {
            setHealth(me, want, Entity{});
            if (often(++g_n.hurtSet)) logf("combat: APPLY_DAMAGE_TO_PED did not stick: set health to %d (%u so far)", want, g_n.hurtSet);
        }
    }
    bool report = g_cfg.damageSync && pvpOn() && !g_down.count(static_cast<uint16_t>(g_myId));
    if ((!report && !g_cfg.deathSync) || g_myId < 0) return;
    if (g_cfg.deathSync && !g_deathSaid) {
        g_deathSaid = true;
        logf("death: on (death_sync=1, respawn_ms=%d, copy_health_floor=%d)", g_cfg.respawnMs, g_cfg.copyHealthFloor);
    }
    uint64_t weapon = 0;
    Vehicle car{};
    if (report) {
        noteMe(me, now);
        weapon = currentWeapon(me);
        if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) car = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);
    }
    combat::Config cfg;
    cfg.report = cfg.mirror = report;
    cfg.death = g_cfg.deathSync;
    cfg.respawnMs = kRespawnMs;
    cfg.respawnAfterDeathMs = static_cast<uint64_t>(g_cfg.respawnMs);
    cfg.floor = g_cfg.copyHealthFloor;
    cfg.byMe = g_cfg.damageByMe;
    cfg.meleeBlame = g_cfg.meleeBlame;
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId || rm.crowd || rm.kind != ENTITY_PLAYER || !rm.spawned || !ENTITY::DOES_ENTITY_EXIST(rm.ped)) continue;
        Track& t = track(id, rm.ped);
        // Restore civilian group after leaving a vehicle (guardedFriendDriver temporarily sets ally group while driving).
        bool inVeh = PED::IS_PED_IN_ANY_VEHICLE(rm.ped, FALSE, FALSE, FALSE) != 0;
        if (t.wasInVeh && !inVeh && g_cfg.copyTarget && pvpOn())
            PED::SET_PED_RELATIONSHIP_GROUP_HASH(rm.ped, static_cast<Hash>(kCivilians));
        t.wasInVeh = inVeh;

        bool ownerDead = rm.haveHealth && rm.dead && !g_down.count(id);
        if (ownerDead && g_cfg.deathSync && !ENTITY::IS_ENTITY_DEAD(rm.ped) && t.tamed != 1) {
            ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, FALSE);
            t.tamed = 2;
        }
        if (!ownerDead && t.tamed == 2) {
            t.tamed = -1;
            if (g_cfg.copyTarget) tame(id, rm);
            else ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, TRUE);
        }
        if (g_cfg.copyMaxHealth) {
            int target = rm.haveHealth && !ownerDead && rm.health > 0 ? cfg.mirrorTarget(rm.health) : 0;
            raiseMaxHealth(t, id, target, now);
        }
        GameCopy g;
        g.ped = rm.ped;
        g.me = me;
        g.car = car;
        g.dmg = hasDamage(rm.ped);
        g.hp = hasHealth(rm.ped);
        int owner = rm.haveHealth ? rm.health : 0;
        combat::Outcome o = t.health.update(g, cfg, g_blame, owner, ownerDead, now);
        if (o.killed && !(t.killedPed == rm.ped)) {
            t.killedPed = rm.ped;
            if (often(++g_n.killed)) logf("death: player %u (%s) died: copy falls and stays down (%u so far)", id, rm.name.c_str(), g_n.killed);
        }
        if (o.respawn) {
            if (often(++g_n.respawned))
                logf("death: player %u (%s) is alive again: respawning copy (%u so far)", id, rm.name.c_str(), g_n.respawned);
            deletePed(rm);
            rm.nextSpawnTry = now;
            g_tracks.erase(id);
            continue;
        }
        if (o.underMin > 0 && often(++g_n.underMin))
            logf("combat: player %u (%s): copy lost %d (<2, ignored; %u so far)", id, rm.name.c_str(), o.underMin, g_n.underMin);
        if (o.unconfirmed > 0 && often(++g_n.unconfirmed))
            logf("combat: player %u (%s): copy lost %d (unconfirmed, ignored; %u so far)", id, rm.name.c_str(), o.unconfirmed, g_n.unconfirmed);
        // What was set (its player's health, or copy_health_floor over it) and what the copy has, not only its player's.
        if (o.noPart && often(++g_n.noPart))
            logf("combat: player %u (%s): copy has no health part: health not set (wanted %d, its player has %d, copy has %d; %u so far)",
                 id, rm.name.c_str(), o.want, owner, o.back, g_n.noPart);
        if (o.unheld && often(++g_n.unheld))
            logf("combat: player %u (%s): health %d did not hold: copy has %d (its player has %d%s; %u so far)", id,
                 rm.name.c_str(), o.want, o.back, owner, o.want != owner ? ", copy_health_floor" : "", g_n.unheld);
        if (o.damage > 0) {
            std::vector<uint8_t> body(12);
            uint16_t target = id, dmg = static_cast<uint16_t>(o.damage);
            uint64_t w = o.byCar ? 0 : weapon;
            if (!w && o.melee) w = kUnarmed;
            std::memcpy(body.data(), &target, 2);
            std::memcpy(body.data() + 2, &dmg, 2);
            std::memcpy(body.data() + 4, &w, 8);
            sendBlob(KIND_HIT, body);
            ++g_n.hits;
            g_n.damage += dmg;
            if (often(g_n.hits))
                logf("combat: hit player %u (%s): %d dmg by %s (recorded: %s; %u hits, %u total)", id, rm.name.c_str(), o.damage,
                     o.byCar ? "car" : o.melee ? "melee" : "weapon", o.recorded ? "yes" : "no", g_n.hits, g_n.damage);
        }
    }
}

bool holdDead(uint16_t id, Remote& rm) {
    // Neither seat handling nor follow/aim tasks may move a knocked-out copy.
    if (holdCarried(id, rm)) return true;
    if (g_down.count(id)) return true;
    return g_cfg.deathSync && id != kMirrorId && !rm.crowd && rm.kind == ENTITY_PLAYER && rm.spawned && rm.haveHealth && rm.dead &&
           ENTITY::IS_ENTITY_DEAD(rm.ped);
}

}  // namespace csync
