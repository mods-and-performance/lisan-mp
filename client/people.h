// What players do to the game's people, in every game (docs/CROWD.md). The people live in the host's game (crowd.h);
// the others see copies. Who does something to a copy tells the host's game (ACT_HURT), where the real one takes it
// and reacts: the game's own reaction first, an order of ours if there is none (mood.h). What a person does about a
// player goes to everyone as their NODE_MOOD, and the copies show it.
// The copies stay invincible: their death is their owner's word only.
//
// Included by vimp.cpp inside its anonymous namespace, after heist.h and crowd.h.
#pragma once
#include "mood.h"

namespace people {

constexpr uint32_t kNoWeapon = 0x4C9EF866;  // what the game's scripts give APPLY_DAMAGE_TO_PED for none
constexpr int kShotDamage = 40, kBlowDamage = 12;

// ---- the calls, guarded --------------------------------------------------------------------------------------------
// The game keeps people far off in a simple form without some parts, and its task orders read those unchecked (found by
// ReVIved-MP, A112). Each part has a lookup by the ped's id.
bool orderable(Ped p) {
    static const uintptr_t kPedParts[] = {0x4DA10F0, 0x4E59150, 0x4E371C0, 0x4EF6280};
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase()), e = resolveEntity(&p);
    uint32_t id = 0;
    if (!base || !e || !readU32(e + 0x9C, id) || (id & 0x3E0000) != 0x60000) return false;
    __try {
        for (uintptr_t rva : kPedParts) {
            static const uint8_t kHead[] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00, 0x75};
            if (std::memcmp(reinterpret_cast<const void*>(base + rva), kHead, sizeof kHead)) return true;  // another build: as before
            if (!reinterpret_cast<uint64_t (*)(uint32_t)>(base + rva)(id)) return false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}
bool guardedFlee(Ped p, Entity from) {
    __try { TASK::TASK_FLEE_PED(p, from, 0, 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedFight(Ped p, Entity who) {
    __try { TASK::TASK_COMBAT_PED(p, who, 0, 16, 0, 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedCower(Ped p, Entity from, int ms) {
    __try { TASK::TASK_COWER(p, ms, from, 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedBlow(Ped p, Entity by, int damage) {
    __try { PED::APPLY_DAMAGE_TO_PED(p, damage, -1, by, TRUE, kNoWeapon); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// A bullet from 1 m off on the shooter's side: they take it as a shot.
bool guardedBullet(Ped p, Ped by, int damage, uint32_t weapon) {
    __try {
        Vector3 a = ENTITY::GET_ENTITY_COORDS(by, FALSE), b = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        float dx = a.x - b.x, dy = a.y - b.y, d = std::sqrt(dx * dx + dy * dy);
        if (d < 0.1f) return false;
        Vector3 from = vec(b.x + dx / d, b.y + dy / d, b.z + 0.3f);
        MISC::SHOOT_SINGLE_BULLET_BETWEEN_COORDS(from, vec(b.x, b.y, b.z + 0.2f), damage, TRUE, static_cast<Hash>(weapon), by, TRUE, -1.0f, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool fightsWith(Ped p, Entity who) {
    return who.valid() && heist::guardedInt([&] { return PED::IS_PED_IN_COMBAT(p, who); }, 0) != 0;
}
bool inMelee(Ped p) { return heist::guardedInt([&] { return PED::IS_PED_IN_MELEE_COMBAT(p); }, 0) != 0; }
bool flees(Ped p) { return heist::guardedInt([&] { return PED::IS_PED_FLEEING(p); }, 0) != 0; }
Entity guardedMeleeTarget(Ped me) {
    __try { return PED::GET_MELEE_TARGET_FOR_PED(me); } __except (EXCEPTION_EXECUTE_HANDLER) { return Entity{}; }
}
float apart(Entity a, Entity b) {
    Vector3 p = ENTITY::GET_ENTITY_COORDS(a, FALSE), q = ENTITY::GET_ENTITY_COORDS(b, FALSE);
    return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z));
}
Ped pedOf(uint16_t player) {
    if (player == g_myId) return PLAYER::PLAYER_PED_ID();
    auto f = g_remotes.find(player);
    return f != g_remotes.end() && f->second.kind == ENTITY_PLAYER && f->second.spawned && heist::guardedThere(f->second.ped) ? f->second.ped : Ped{};
}
const char* name(uint8_t m) {
    static const char* const kNames[] = {"calm", "gives up", "dead", "scared", "runs", "fights"};
    return m < 6 ? kNames[m] : "?";
}

// ---- what we do ------------------------------------------------------------------------------------------------------
// To a copy: their owner is told. To one of our own in a store: theirs reacts in the others' games too (heist.h).
void weDid(Entity to, uint8_t how, uint16_t damage, uint64_t now) {
    for (auto& [id, rm] : g_remotes) {
        if (!rm.spawned || rm.ped != to) continue;
        if (!rm.crowd || rm.kind != ENTITY_PED) return;  // another player: not theirs to take (yet)
        std::vector<uint8_t> b = {heist::ACT_HURT, static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8), how,
                                  static_cast<uint8_t>(damage), static_cast<uint8_t>(damage >> 8)};
        sendBlob(11, b);
        static int said = 0;
        if (said++ < 60) logf("people: we %s person %u: their game is told", how == mood::AIM ? "point a gun at" : how == mood::BLOW ? "hit" : "shoot", id);
        return;
    }
    // On the street our own react by themselves, and their copies with them.
    if (heist::g_inside == 1 && how != mood::AIM) heist::weTouch(to, now);
}
void ours(Ped me, uint64_t now) {
    static uint64_t shotAt = 0, blowAt = 0, lookAt = 0, aimSince = 0;
    static std::map<uint64_t, uint64_t> aimed;  // when each was last told of
    if (ENTITY::IS_ENTITY_DEAD(me) || PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) return;
    Entity t;
    if (now - shotAt >= 120 && PED::IS_PED_SHOOTING(me) && guardedMyAimTarget(t)) {
        shotAt = now;
        weDid(t, mood::SHOT, kShotDamage, now);
    }
    if (now - lookAt < 100) return;
    lookAt = now;
    if (guardedMyAimTarget(t) && guardedIsGun(heist::guardedWeapon(me)) && apart(me, t) < 20.0f) {
        if (!aimSince) aimSince = now;
        uint64_t& last = aimed[t.b];
        if (now - aimSince >= 400 && now - last >= 5000) {
            last = now;
            weDid(t, mood::AIM, 0, now);
        }
        if (aimed.size() > 64) aimed.clear();
    } else {
        aimSince = 0;
    }
    if (now - blowAt >= 900 && inMelee(me)) {
        t = guardedMeleeTarget(me);
        if (heist::guardedThere(t) && apart(me, t) < 2.0f) {
            blowAt = now;
            weDid(t, mood::BLOW, kBlowDamage, now);
        }
    }
}

// ---- the host: what our people do -----------------------------------------------------------------------------------
struct Track {
    mood::React react;
    uint16_t by = 0;
    uint8_t said = held::FREE;
    uint16_t saidBy = 0;
    uint64_t saidAt = 0;
};
std::map<uint16_t, Track> g_tracks;  // by our number for them (crowd.h)

uint8_t moodOf(Ped p, const Track& t, uint16_t& about) {
    about = t.by;
    if (heist::guardedDead(p)) return held::DEAD;
    if (heist::guardedGives(p)) return held::HELD;
    if (fightsWith(p, PLAYER::PLAYER_PED_ID())) return about = static_cast<uint16_t>(g_myId), held::FIGHTS;
    for (auto& [id, rm] : g_remotes)
        if (rm.kind == ENTITY_PLAYER && rm.spawned && fightsWith(p, rm.ped)) return about = id, held::FIGHTS;
    if (t.by && t.react.want == held::FIGHTS && inMelee(p)) return held::FIGHTS;
    if (flees(p)) {
        if (!about) about = static_cast<uint16_t>(g_myId);
        return held::FLEES;
    }
    return held::FREE;
}
void onHurt(const std::vector<uint8_t>& b) {
    if (b.size() != 8 || b[5] > mood::SHOT) return;
    uint16_t by = static_cast<uint16_t>(b[1] | b[2] << 8), net = static_cast<uint16_t>(b[3] | b[4] << 8);
    int damage = std::min(b[6] | b[7] << 8, 200);
    uint8_t how = b[5];
    uint64_t now = nowMs();
    for (auto& [local, m] : crowd::g_mine) {
        if (m.net != net || m.kind != ENTITY_PED) continue;
        Ped who = pedOf(by);
        if (!who.valid() || !heist::guardedThere(m.e) || heist::guardedDead(m.e) || !orderable(m.e)) return;
        Track& t = g_tracks[local];
        t.by = by;
        uint16_t about = 0;
        mood::happened(t.react, mood::wants(how, local, moodOf(m.e, t, about)), now);
        bool ok = true;
        auto f = g_remotes.find(by);
        if (how == mood::SHOT) ok = guardedBullet(m.e, who, damage, f != g_remotes.end() && f->second.weaponGiven ? static_cast<uint32_t>(f->second.weaponGiven) : 0x362C337Eu);
        if (how == mood::BLOW) {
            ok = guardedBlow(m.e, who, damage);
            // Their copy throws the punch, for a moment left to the game.
            if (f != g_remotes.end() && apart(who, m.e) < 2.5f) {
                if (!f->second.punchUntil && orderable(who)) guardedFight(who, m.e);
                f->second.punchUntil = now + 1400;
            }
        }
        static int said = 0;
        if (said++ < 60)
            logf("people: player %u (%s) %s our person %u, %.1f m from them%s", by, heist::nameOfRemote(by).c_str(),
                 how == mood::AIM ? "points a gun at" : how == mood::BLOW ? "hits" : "shoots", local, apart(who, m.e), ok ? "" : ": CRASHED (guarded)");
        return;
    }
}
// Their car was taken (crowd.h): the driver takes it as a blow, the others run.
void robbed(uint16_t local, uint16_t by, bool drove, uint64_t now) {
    Track& t = g_tracks[local];
    t.by = by;
    mood::happened(t.react, drove ? mood::wants(mood::BLOW, local, held::FREE) : held::FLEES, now);
}
void hostMoods(uint64_t now) {
    static uint64_t next = 0;
    if (now < next) return;
    next = now + 250;
    for (auto it = g_tracks.begin(); it != g_tracks.end();) it = crowd::g_mine.count(it->first) ? std::next(it) : g_tracks.erase(it);
    for (auto& [local, m] : crowd::g_mine) {
        if (m.kind != ENTITY_PED || m.car || !m.net || !heist::guardedThere(m.e)) continue;
        Track& t = g_tracks[local];
        uint16_t about = 0;
        uint8_t is = moodOf(m.e, t, about);
        mood::Do d = mood::next(t.react, is, now);
        if (d == mood::ORDER) {
            Ped who = pedOf(t.by);
            bool can = who.valid() && orderable(m.e);
            bool ok = can && (t.react.want == held::FIGHTS ? guardedFight(m.e, who) : guardedFlee(m.e, who));
            logf("people: our person %u did nothing about it: told to %s%s", local, t.react.want == held::FIGHTS ? "fight" : "run",
                 ok ? "" : can ? ": CRASHED (guarded)" : " (not possible now)");
        } else if (d != mood::NOTHING) {
            logf("people: our person %u: %s%s", local, d == mood::FAILED ? "the order had NO effect, still " : d == mood::OWN ? "by itself " : "as told ", name(is));
        }
        if (is == t.said && (is != held::FIGHTS || about == t.saidBy)) continue;
        if (now - t.saidAt < 500) continue;
        t.said = is, t.saidBy = about, t.saidAt = now;
        crowd::tell(m, NODE_MOOD, {is, static_cast<uint8_t>(about), static_cast<uint8_t>(about >> 8)});
        static int said = 0;
        if (said++ < 80) logf("people: our person %u %s (about player %u), told", local, name(is), about);
    }
}
// Another player's shot: our own people near them run, as from ours (the game does not see a copy's shot as one).
void scare(Ped shooter, uint64_t now) {
    static std::map<uint64_t, uint64_t> ran;
    static uint64_t next = 0;
    if (now < next || !heist::guardedThere(shooter)) return;
    next = now + 1000;
    if (ran.size() > 256) ran.clear();
    Ped me = PLAYER::PLAYER_PED_ID();
    Ped around[64];
    int n = guardedNearbyPeds(shooter, around, 64), sent = 0;
    for (int i = 0; i < n && sent < 8; ++i) {
        Ped p = around[i];
        if (!heist::guardedThere(p) || crowd::ofAPlayer(p, me) || heist::guardedDead(p) || ENTITY::IS_ENTITY_A_MISSION_ENTITY(p)) continue;
        if (apart(p, shooter) > 30.0f || PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE) || !PED::IS_PED_HUMAN(p) || flees(p)) continue;
        uint64_t& last = ran[p.b];
        if ((last && now - last < mood::kAgainMs) || !orderable(p)) continue;
        last = now;
        sent += guardedFlee(p, shooter);
    }
    static int said = 0;
    if (sent && said++ < 20) logf("people: %d of ours run from another player's shots", sent);
}

// ---- the others: the copies show it ---------------------------------------------------------------------------------
// From crowd::drivePed. true: what they do moves them, not their pose.
bool show(uint16_t id, Remote& rm, uint64_t now) {
    if (rm.mood != rm.moodShown) {
        static int said = 0;
        if (said++ < 80) logf("people: person %u %s (about player %u)", id, name(rm.mood), rm.moodBy);
        if (rm.moodAt && orderable(rm.ped)) heist::guardedLetGo(rm.ped);  // what we told them is over
        rm.follow = follow::State{};
        rm.moodShown = rm.mood;
        rm.moodAt = 0;
        rm.moodHow = held::Theirs{};
    }
    if (rm.mood == held::FREE || rm.mood == held::FLEES) return false;  // running is in their pose
    if (rm.mood == held::DEAD) {
        if (!rm.moodAt) {
            rm.moodAt = now;
            ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, FALSE);
            if (!heist::guardedFall(rm.ped)) logf("people: person %u would not go down (guarded)", id);
        }
        return true;
    }
    Ped who = pedOf(rm.moodBy);
    if (!who.valid() || !orderable(rm.ped)) return false;
    if (rm.mood == held::HELD) {
        held::What w = held::next(rm.moodHow, heist::guardedGives(rm.ped), now);
        if (w != held::NOTHING) heist::guardedGiveUp(rm.ped, who, w), rm.moodAt = now;
        return true;
    }
    // They fight: by the game itself, at our copy of who they fight, or at us. Too far from where they really are: back.
    Pose p;
    if (poseAt(rm, renderTime(rm, now), p)) {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
        if (std::hypot(c.x - p.pos[0], c.y - p.pos[1]) > 8.0f) {
            rm.moodAt = 0;
            return false;
        }
    }
    if (!rm.moodAt || now - rm.moodAt > 10000) {
        rm.moodAt = now;
        if (!fightsWith(rm.ped, who)) guardedFight(rm.ped, who);
    }
    return true;
}
// From drive(): a player's copy left to the game while it throws a punch.
bool punching(Remote& rm, uint64_t now) {
    if (!rm.punchUntil) return false;
    if (now < rm.punchUntil) return true;
    rm.punchUntil = 0;
    if (orderable(rm.ped)) heist::guardedLetGo(rm.ped);
    rm.follow = follow::State{};
    return false;
}

// Every frame, after heist::step.
void step(Ped me, uint64_t now) {
    if (g_myId < 0 || !me.valid()) return;
    ours(me, now);
    if (crowd::canRun()) {
        perfspan::Span span(perfspan::g_moods);
        hostMoods(now);
    }
}

}  // namespace people
