// The same police after everyone in a robbery (docs/HEIST.md, shared_police=1; off until it is tested in the game).
// Players together have one game's streets (crowd.h), and its police are shared first, as police, with their gun:
// - Every player with this on says how many stars they have (NODE_WANTED, on their own entity). Who has it off, or an
//   older client, says nothing and is never gone after.
// - The host's game: some of its police near such a player are told to fight that player's copy. What they do goes to
//   everyone as any person's does (people.h, NODE_MOOD), so in that player's game the copies shoot at them.
// - That player's game: while such a copy fights us, our own police leave us alone (SET_POLICE_IGNORE_PLAYER). It is
//   undone as soon as none does any more, we have no stars, the streets are ours, or we leave. Nothing is deleted.
// Not known yet, for the log to say: whether the police the game sends are its mission entities (crowd.h leaves those
// out), and whether our stars hold while our own police look away.
//
// Included inside vimp.cpp's namespace, after people.h. In vimp.log: "police: ...".
#pragma once

namespace police {

constexpr uint8_t NODE_WANTED = 12;       // after look.h's
constexpr float kOrderM = 70.0f;          // from the player they are sent after
constexpr uint64_t kOrderAgainMs = 5000;  // the same one is not told again sooner
constexpr uint64_t kGoneMs = 4000;        // no copy fought us for this long: our own police are back
bool g_ignored = false;  // our police leave g_ignoredMe alone: the game took it
Ped g_ignoredMe;
uint64_t g_foughtAt = 0;

bool guardedIgnore(Ped me, bool on) {
    __try { PLAYER::SET_POLICE_IGNORE_PLAYER(me, on); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Asked for again until the game takes it, a second apart.
void ignore(Ped me, bool on, const char* why) {
    static uint64_t next = 0;
    uint64_t now = nowMs();
    if (on == g_ignored || !me.valid() || now < next) return;
    bool ok = guardedIgnore(me, on);
    if (ok) g_ignored = on, g_ignoredMe = me;
    else next = now + 1000;
    logf("police: our own police %s (%s)%s", on ? "leave us to the shared ones" : "are after us again", why, ok ? "" : ": CRASHED (guarded)");
}

void tellStars(uint64_t now) {
    static int said = 0, as = -1;
    static uint64_t next = 0;
    if (as != g_myId) as = g_myId, said = 0;  // the server starts from none
    int is = g_cfg.sharedPolice ? heist::g_stars : 0;
    if (is == said || now < next) return;
    next = now + 250, said = is;
    pushNode(static_cast<uint16_t>(g_myId), NODE_WANTED, {static_cast<uint8_t>(is)});
}

// Our police, shared: half of those near a wanted player fight that player, the others are the game's to lead.
void host(Ped me, uint64_t now) {
    static uint64_t next = 0, sayAt = 0;
    static std::map<uint16_t, uint64_t> told;  // by our number for them
    static int orders = 0, crashed = 0;
    if (now < next) return;
    next = now + 500;
    for (auto it = told.begin(); it != told.end();) it = crowd::g_mine.count(it->first) ? std::next(it) : told.erase(it);
    int cops = 0, onThem = 0, wanted = 0;
    for (auto& [id, rm] : g_remotes) wanted += rm.kind == ENTITY_PLAYER && !rm.left && rm.stars > 0;
    for (auto& [local, m] : crowd::g_mine) {
        if (!m.police || m.kind != ENTITY_PED || !heist::guardedThere(m.e) || heist::guardedDead(m.e)) continue;
        ++cops;
        if (m.car || !m.net) continue;
        Ped best;
        float bestD = kOrderM;
        for (auto& [id, rm] : g_remotes) {
            if (rm.kind != ENTITY_PLAYER || rm.left || rm.dead || rm.stars <= 0 || !rm.spawned || !heist::guardedThere(rm.ped)) continue;
            float d = people::apart(m.e, rm.ped);
            if (d < bestD) bestD = d, best = rm.ped;
        }
        if (!best.valid()) continue;
        if (people::fightsWith(m.e, best)) { ++onThem; continue; }
        // We are wanted too: every other one is ours.
        if (heist::g_stars > 0 && (local & 1) && people::apart(m.e, me) < kOrderM) continue;
        uint64_t& last = told[local];
        if ((last && now - last < kOrderAgainMs) || !people::orderable(m.e)) continue;
        last = now;
        people::guardedFight(m.e, best) ? ++orders : ++crashed;
    }
    if (now - sayAt >= 5000 && (wanted || (cops && heist::g_stars > 0))) {
        sayAt = now;
        logf("police: we share %d, %d of them fight another player (%d wanted); told to %d times, %d crashed (guarded); "
             "the last look saw %d police, %d of them the story's (not shared)",
             cops, onThem, wanted, orders, crashed, crowd::g_copsSeen, crowd::g_copsMission);
    }
}

void theirs(Ped me, uint64_t now) {
    static uint64_t sayAt = 0;
    int copies = 0, onUs = 0;
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || !rm.police || rm.left || !rm.spawned || rm.hiddenNoCar || rm.hiddenForLook ||
            now > rm.lastSeen + kGoneMs || !heist::guardedThere(rm.ped) || heist::guardedDead(rm.ped)) continue;
        ++copies;
        onUs += rm.mood == held::FIGHTS && rm.moodBy == g_myId;
    }
    if (onUs) g_foughtAt = now;
    if (now - sayAt >= 5000 && copies && (heist::g_stars > 0 || onUs)) {
        sayAt = now;
        logf("police: %d shared police here, %d fight us; we have %d stars, our own police %s", copies, onUs, heist::g_stars,
             g_ignored ? "leave us alone" : "are after us too");
    }
    if (heist::g_stars > 0 && onUs) ignore(me, true, "shared ones fight us");
    else if (g_ignored && !heist::g_stars) ignore(me, false, "no stars any more");
    else if (g_ignored && now - g_foughtAt > kGoneMs) ignore(me, false, "no shared one fights us any more");
}

// Every frame, after people::step.
void step(Ped me, uint64_t now) {
    if (!me.valid()) return;  // undone once we are there again
    if (g_ignored && !(g_ignoredMe == me)) {  // another character, or a new body
        if (heist::guardedThere(g_ignoredMe)) guardedIgnore(g_ignoredMe, false);
        ignore(me, false, "we are someone else now");
    }
    if (g_myId < 0) return ignore(me, false, "no server");  // we left, or it was lost
    tellStars(now);
    if (!g_cfg.sharedPolice) return ignore(me, false, "shared_police is off");
    if (crowd::running()) {
        ignore(me, false, "the streets are ours");
        host(me, now);
    } else {
        theirs(me, now);
    }
}

}  // namespace police
