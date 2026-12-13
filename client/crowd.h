// The same people and traffic for everyone (docs/CROWD.md). One game is the host (crowd=host in its vimp.ini): the
// nearest of its own people and cars are claimed as entities of its own (ENTITY_PED, ENTITY_VEHICLE) and their poses
// sent, as a player's car is. The other games keep their own population off (players_only=1) and show copies.
//
// Included inside vimp.cpp's namespace, before population.h.
// Host: only while another player is here. Every 500 ms the people and cars near any player are listed; what the game
// has as a mission entity (clerks, a story's people, our copies, cars players took) is left out, and so are people
// indoors. crowd_cars (12) and crowd_peds (15, on foot) are the most shared at once; drivers come with their cars.
// Others: the copies are made by a script of their own (spawnerMain). Making one holds the script that asks for up
// to a second, and the main one must go on sending our pose and moving the others. Copies cannot be hurt and their
// doors are locked (their owner's game drives them).
#pragma once

namespace crowd {

constexpr float kTakeM = 110.f, kKeepM = 150.f;  // from the nearest player: shared from here, let go past there
constexpr uint16_t kFirstLocal = 1000;           // our numbers in CLAIMs (our own cars use 1 to 250)

struct Mine {
    Entity e;
    uint8_t kind = ENTITY_PED;
    uint16_t net = 0;
    uint64_t model = 0;
    bool told = false;
    uint16_t car = 0;       // a driver: our number of its car
    int32_t sentCar = -1;   // the VEHICLE node last sent (its car's net)
    float prev[3] = {};
    uint64_t prevT = 0;
    Ride ride;              // a car: how high it sits
    float dist = 0;         // to the nearest player, at the last look
    uint64_t diedAt = 0;    // shared dead this long (kDeadMs): the copies lie there too
};
constexpr uint64_t kDeadMs = 60000;
std::map<uint16_t, Mine> g_mine;
uint16_t g_next = kFirstLocal;
uint64_t g_lookAt = 0, g_sayAt = 0;
int g_seenPeds = 0, g_seenCars = 0;  // the last look: fit to share, before the limits

bool hosting() {
    static const bool on = iniString("crowd", "0") == "host";
    return on;
}
int limitOf(const char* key, const char* def, int top) { return std::clamp(std::atoi(iniString(key, def).c_str()), 0, top); }

// GET_PED_NEARBY_VEHICLES, read as guardedNearbyPeds reads the people (an array object in the out cell). Not proven in
// this build: 0 or -1 here still leaves the cars of the drivers nearby.
int guardedNearbyCars(Ped center, uint64_t session, Vehicle* out, int max) {
    alignas(16) uint64_t cell[8] = {};
    int n = 0;
    __try {
        vh::invoke<void>(0x05DEF27D30079634ull, center, reinterpret_cast<Any>(&cell[0]));
        if (cell[0] < 0x10000) return 0;
        const uint64_t* q = reinterpret_cast<const uint64_t*>(cell[0]);
        for (int i = 0; i + 1 < 0x800 / 8 && n < max; i++)
            if (q[i] == session && q[i + 1]) {
                out[n].a = q[i], out[n].b = q[i + 1];
                ++n, ++i;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return n;
}

void letGo(std::map<uint16_t, Mine>::iterator& it) {
    if (it->second.net && g_myId >= 0) {
        Item g;
        g.kind = ITEM_GONE;
        g.net = it->second.net;
        g_relSend.push(g);
    }
    it = g_mine.erase(it);
}

// The server welcomed us anew: it has none of these any more.
void newSession() { g_mine.clear(); }

// The server's answer to a CLAIM of ours. false: not one of these.
bool onMine(uint16_t local, uint16_t net) {
    if (local < kFirstLocal) return false;
    auto f = g_mine.find(local);
    if (f != g_mine.end()) {
        f->second.net = net;
        return true;
    }
    Item g;  // let go before the answer came
    g.kind = ITEM_GONE;
    g.net = net;
    g_relSend.push(g);
    return true;
}

float toPlayers(const Vector3& at, const std::vector<Vector3>& players) {
    float best = 1e9f;
    for (auto& p : players) best = std::min(best, std::hypot(at.x - p.x, at.y - p.y));
    return best;
}

bool ofAPlayer(Entity e, Ped me) {
    if (e == me) return true;
    for (auto& [id, rm] : g_remotes)
        if (rm.spawned && rm.ped == e) return true;
    return false;
}

// Why what the game listed was not fit, at the last look (for the log).
struct Why { int dead = 0, ours = 0, mission = 0, indoors = 0, air = 0; } g_why;

// Fit to share: there, alive, the game's own (no mission entity); people: not indoors, nor birds in the air.
bool fit(Entity e, uint8_t kind, Ped me) {
    if (!ENTITY::DOES_ENTITY_EXIST(e) || ENTITY::IS_ENTITY_DEAD(e)) return ++g_why.dead, false;
    if (ofAPlayer(e, me)) return ++g_why.ours, false;
    if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(e)) return ++g_why.mission, false;
    if (kind == ENTITY_PED) {
        if (INTERIOR::GET_INTERIOR_FROM_ENTITY(e) != 0) return ++g_why.indoors, false;
        if (ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(e, FALSE) > 4.0f && !PED::IS_PED_IN_ANY_VEHICLE(e, FALSE, FALSE, FALSE)) return ++g_why.air, false;
        return true;
    }
    for (int s = -1; s < 4; ++s) {
        Entity in = pedInSeat(e, s);
        if (in.valid() && ofAPlayer(in, me)) return ++g_why.ours, false;
    }
    return true;
}

uint16_t localOf(Entity e) {
    for (auto& [l, m] : g_mine)
        if (m.e == e) return l;
    return 0;
}

uint16_t share(Entity e, uint8_t kind, float dist, uint16_t car) {
    uint64_t model = modelOf(e);
    if (!model) model = modelKeyOf(e);
    if (!model) return 0;
    uint16_t local = g_next;
    g_next = g_next >= 60000 ? kFirstLocal : static_cast<uint16_t>(g_next + 1);
    Mine& m = g_mine[local];
    m = Mine{};
    m.e = e, m.kind = kind, m.model = model, m.dist = dist, m.car = car;
    Item c;
    c.kind = ITEM_CLAIM;
    c.local = local;
    c.entityKind = kind;
    g_relSend.push(c);
    return local;
}

void look(Ped me, uint64_t now) {
    static const int maxCars = limitOf("crowd_cars", "12", 40), maxPeds = limitOf("crowd_peds", "15", 40);
    g_why = Why{};
    std::vector<Ped> centers{me};
    for (auto& [id, rm] : g_remotes)
        if (rm.kind == ENTITY_PLAYER && id != kMirrorId && rm.spawned && !rm.left) centers.push_back(rm.ped);
    std::vector<Vector3> players;
    for (auto& c : centers) players.push_back(ENTITY::GET_ENTITY_COORDS(c, FALSE));

    // What is near: people on foot, and cars (a driver's, and the parked ones).
    struct Found { Entity e, driver; float d; };
    std::vector<Found> peds, cars;
    auto addCar = [&](Vehicle v, Entity driver) {
        for (auto& c : cars)
            if (c.e == v) {
                if (driver.valid()) c.driver = driver;
                return;
            }
        if (!fit(v, ENTITY_VEHICLE, me)) return;
        cars.push_back({v, driver, toPlayers(ENTITY::GET_ENTITY_COORDS(v, FALSE), players)});
    };
    int rawPeds = 0, rawCars = 0;
    for (auto& c : centers) {
        Ped around[128];
        int n = guardedNearbyPeds(c, around, 128);
        rawPeds += std::max(0, n);
        for (int i = 0; i < n; ++i) {
            Ped p = around[i];
            bool had = false;
            for (auto& f : peds) had = had || f.e == p;
            if (had || !fit(p, ENTITY_PED, me)) continue;
            if (PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE)) {
                Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, p, FALSE);  // GET_VEHICLE_PED_IS_USING
                if (v.valid()) addCar(v, pedInSeat(v, -1) == p ? Entity(p) : Entity{});
                continue;
            }
            peds.push_back({p, Entity{}, toPlayers(ENTITY::GET_ENTITY_COORDS(p, FALSE), players)});
        }
        Vehicle closeBy[128];
        int k = guardedNearbyCars(c, me.a, closeBy, 128);
        rawCars += std::max(0, k);
        for (int i = 0; i < k; ++i) addCar(closeBy[i], Entity{});
    }
    auto nearer = [](const Found& a, const Found& b) { return a.d < b.d; };
    std::sort(peds.begin(), peds.end(), nearer);
    std::sort(cars.begin(), cars.end(), nearer);
    g_seenPeds = static_cast<int>(peds.size()), g_seenCars = static_cast<int>(cars.size());

    // Let go: gone, dead, taken by a player or a script, too far; a driver whose car went or who got out.
    int nCars = 0, nPeds = 0;
    for (int pass = 0; pass < 2; ++pass)  // cars first: their drivers look for them
        for (auto it = g_mine.begin(); it != g_mine.end();) {
            Mine& m = it->second;
            if ((m.kind == ENTITY_VEHICLE) != (pass == 0)) { ++it; continue; }
            bool keep = fit(m.e, m.kind, me);
            if (!keep && m.kind == ENTITY_PED && !m.car && ENTITY::DOES_ENTITY_EXIST(m.e) && ENTITY::IS_ENTITY_DEAD(m.e)) {
                if (!m.diedAt) m.diedAt = now;
                keep = now - m.diedAt < kDeadMs;
            }
            if (keep) {
                m.dist = toPlayers(ENTITY::GET_ENTITY_COORDS(m.e, FALSE), players);
                keep = m.dist < kKeepM;
            }
            if (keep && m.kind == ENTITY_PED) {
                bool in = PED::IS_PED_IN_ANY_VEHICLE(m.e, FALSE, FALSE, FALSE);
                auto car = g_mine.find(m.car);
                keep = m.car ? in && car != g_mine.end() && pedInSeat(car->second.e, -1) == m.e : !in;
            }
            if (!keep) { letGo(it); continue; }
            if (m.kind == ENTITY_VEHICLE) ++nCars;
            else if (!m.car) ++nPeds;
            ++it;
        }

    // Full, and something much nearer waits: the furthest one makes room (one a look, so copies do not flicker).
    auto makeRoom = [&](uint8_t kind, float d) {
        auto furthest = g_mine.end();
        for (auto it = g_mine.begin(); it != g_mine.end(); ++it)
            if (it->second.kind == kind && !it->second.car && (furthest == g_mine.end() || it->second.dist > furthest->second.dist)) furthest = it;
        if (furthest == g_mine.end() || d > furthest->second.dist * 0.5f) return false;
        uint16_t local = furthest->first;
        letGo(furthest);
        for (auto it = g_mine.begin(); it != g_mine.end();)
            if (it->second.car == local) letGo(it);
            else ++it;
        return true;
    };
    bool roomMade = false;
    for (auto& c : cars) {
        if (c.d > kTakeM) break;
        uint16_t local = localOf(c.e);
        if (!local) {
            if (nCars >= maxCars) {
                if (roomMade || !maxCars || !makeRoom(ENTITY_VEHICLE, c.d)) continue;  // not break: a shared one's new driver may follow
                roomMade = true, --nCars;
            }
            local = share(c.e, ENTITY_VEHICLE, c.d, 0);
            if (!local) continue;
            ++nCars;
        }
        if (c.driver.valid() && !localOf(c.driver)) share(c.driver, ENTITY_PED, c.d, local);
    }
    roomMade = false;
    for (auto& p : peds) {
        if (p.d > kTakeM) break;
        if (localOf(p.e)) continue;
        if (nPeds >= maxPeds) {
            if (roomMade || !maxPeds || !makeRoom(ENTITY_PED, p.d)) break;
            roomMade = true, --nPeds;
        }
        if (share(p.e, ENTITY_PED, p.d, 0)) ++nPeds;
    }
    if (now - g_sayAt >= 10000) {
        g_sayAt = now;
        int within = 0, withinCars = 0;
        for (auto& p : peds) within += p.d <= kTakeM;
        for (auto& c : cars) withinCars += c.d <= kTakeM;
        logf("crowd: sharing %d cars and %d people on foot (%zu entities) of %d and %d within %.0f m; the game listed %d cars, %d people; "
             "left out: %d dead, %d players', %d the story's, %d indoors, %d in the air; this look took %llu ms",
             nCars, nPeds, g_mine.size(), withinCars, within, kTakeM, rawCars, rawPeds, g_why.dead, g_why.ours, g_why.mission,
             g_why.indoors, g_why.air, (unsigned long long)(nowMs() - now));
    }
}

// Every tick of ours (20 a second), from sendStage2's place: the host's side.
void hostStep(Ped me, uint64_t now) {
    if (!hosting() || !me.valid()) return;
    if (g_myId < 0) return;
    bool others = false;
    for (auto& [id, rm] : g_remotes) others = others || (rm.kind == ENTITY_PLAYER && id != kMirrorId && !rm.left);
    if (!others) {
        for (auto it = g_mine.begin(); it != g_mine.end();) letGo(it);
        return;
    }
    if (now - g_lookAt >= 500) {
        g_lookAt = now;
        look(me, now);
    }
    for (auto& [local, m] : g_mine) {
        if (!m.net || !ENTITY::DOES_ENTITY_EXIST(m.e)) continue;
        if (!m.told || (m.kind == ENTITY_VEHICLE && m.ride.news())) {
            std::vector<uint8_t> d(16, 0);
            std::memcpy(d.data(), &m.model, 8);
            d[8] = 1;  // APPEARANCE's second word: 1, the crowd's
            m.ride.put(d);
            pushNode(m.net, NODE_APPEARANCE, d);
            m.told = true;
        }
        if (m.car) {
            auto car = g_mine.find(m.car);
            int32_t net = car != g_mine.end() ? car->second.net : 0;
            if (net && net != m.sentCar) {
                pushNode(m.net, NODE_VEHICLE, vehicleData(static_cast<uint16_t>(net), -1));
                m.sentCar = net;
            }
        }
        Vector3 at = ENTITY::GET_ENTITY_COORDS(m.e, FALSE);
        Pose p;
        p.pos[0] = at.x, p.pos[1] = at.y, p.pos[2] = at.z;
        p.heading = ENTITY::GET_ENTITY_HEADING(m.e);
        if (m.kind == ENTITY_VEHICLE) {
            Vector3 r = vh::invoke<Vector3>(0x3CD34B701F635079ull, m.e, 2);  // GET_ENTITY_ROTATION
            p.rot[0] = r.x, p.rot[1] = r.y;
        } else {
            p.flags = m.car ? static_cast<uint8_t>(F_VEHICLE) : stateFlags(m.e);
        }
        if (m.prevT && now > m.prevT) {
            float dt = static_cast<float>(now - m.prevT) / 1000.0f;
            for (int k = 0; k < 3; ++k) p.vel[k] = (p.pos[k] - m.prev[k]) / dt;
            if (p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] > 100.f * 100.f) p.vel[0] = p.vel[1] = p.vel[2] = 0;
        }
        if (m.kind == ENTITY_VEHICLE && m.ride.look(ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(m.e, FALSE), p.vel[2], p.rot[0], p.rot[1]))
            p.flags |= kCarOnGround;
        std::memcpy(m.prev, p.pos, sizeof m.prev);
        m.prevT = now;
        Writer w(MOVE);
        w.put<uint16_t>(m.net);
        w.put<uint32_t>(++g_seq);
        w.put<uint32_t>(g_clock.serverNow(now));
        w.pose(p);
        sendMsg(w);
    }
}

// The host's game keeps its people and traffic, thinned by crowd_density (0.5): what is past the limits, only the host
// sees. From population::step, in place of players_only's clearing.
void density() {
    static const float k = std::clamp(static_cast<float>(std::atof(iniString("crowd_density", "0.5").c_str())), 0.0f, 1.0f);
    if (k >= 1.0f) return;
    PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(k);
    PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(k);
    VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(k);
    VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(k);
    VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(k);
}

// ---- the others: copies ---------------------------------------------------------------------------------------------
int g_made = 0, g_failed = 0;
uint64_t g_madeMs = 0;

// A person of the crowd, moved as a player's copy is (follow.h), without what only players do.
void drivePed(uint16_t id, Remote& rm, uint64_t now) {
    if (!ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
        rm.spawned = false;
        rm.ped = Ped{};
        rm.nextSpawnTry = now + 1000;
        return;
    }
    Pose p;
    if (!poseAt(rm, renderTime(rm, now), p)) return;
    if (seatPed(id, rm, now)) return;
    if (people::show(id, rm, now)) return;  // gives up, fights or is dead (people.h)
    Vector3 cur = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    float dx = p.pos[0] - cur.x, dy = p.pos[1] - cur.y, dz = p.pos[2] - cur.z;
    rm.lastErr = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dz > 0.8f && !(p.flags & F_FALL) && now - rm.floatSince > 1000) {  // sinking: no floor loaded here yet
        rm.floatSince = now;
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, vec(p.pos[0], p.pos[1], p.pos[2]), FALSE, FALSE, FALSE, -1.0f);
        return;
    }
    float zVel = 0;
    if (rm.prevZT && now > rm.prevZT) zVel = (cur.z - rm.prevZ) / (static_cast<float>(now - rm.prevZT) / 1000.0f);
    rm.prevZ = cur.z;
    rm.prevZT = now;
    follow::Params fk;
    fk.teleportM = g_cfg.teleportM;
    fk.maxRate = g_cfg.maxRate;
    fk.minRate = g_cfg.minRate;
    if (g_cfg.taskMs > 0) fk.taskEveryMs = static_cast<uint32_t>(g_cfg.taskMs);
    fk.nudgeRate = g_cfg.nudge;
    fk.farSlideRate = g_cfg.farSlide;
    fk.retaskTurnDeg = std::max(g_cfg.retaskDeg, 10.0f);  // many of them: an order only when it changes something
    follow::Target tg{};
    for (int i = 0; i < 3; ++i) tg.pos[i] = p.pos[i], tg.vel[i] = p.vel[i];
    tg.heading = p.heading;
    tg.gait = p.flags & GAIT_MASK;
    float curA[3] = {cur.x, cur.y, cur.z}, curV[3] = {0, 0, zVel};
    follow::Step o = follow::step(g_cfg.move, fk, rm.follow, tg, curA, curV, now);
    if (o.place)
        ENTITY::SET_ENTITY_COORDS(rm.ped, vec(o.placePos[0], o.placePos[1], o.placePos[2]), FALSE, FALSE, FALSE,
                                  o.err > fk.teleportM, -1.0f);
    if (o.heading) ENTITY::SET_ENTITY_HEADING(rm.ped, p.heading);
    if (o.task)
        TASK::TASK_GO_TO_COORD_ANY_MEANS(rm.ped, vec(o.goal[0], o.goal[1], o.goal[2]), o.blend, Entity{}, FALSE, 0, g_cfg.anyMeansRange);
    if (o.stand) {
        TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
        TASK::TASK_STAND_STILL(rm.ped, -1);
    }
    if (o.moveRate > 0 && !g_cfg.noRate) PED::SET_PED_MOVE_RATE_OVERRIDE(rm.ped, o.moveRate);
    if (o.setVel) ENTITY::SET_ENTITY_VELOCITY(rm.ped, vec(o.vel[0], o.vel[1], o.vel[2]));
}

// The next copy to make: the nearest to us; a driver only once its car is here.
uint16_t nextToMake(Ped me, uint64_t now, Pose& at) {
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    uint16_t best = 0;
    float bestD = 1e9f;
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || rm.spawned || rm.left || !rm.haveInfo || now < rm.nextSpawnTry) continue;
        Pose p;
        if (!poseAt(rm, renderTime(rm, now), p)) continue;
        if (rm.kind == ENTITY_PED && (p.flags & F_VEHICLE) && !vehicleFor(rm.vehNet).valid()) continue;
        float d = std::hypot(p.pos[0] - mine.x, p.pos[1] - mine.y);
        // A car put down on top of us would throw us about.
        if (rm.kind == ENTITY_VEHICLE && d < 4.0f) continue;
        if (d < bestD) bestD = d, best = id, at = p;
    }
    return best;
}

// A script of its own (see the top). g_remotes may lose the entry while a copy is being made: it is looked up again.
void spawnerMain() {
    while (true) {
        WAIT(50);
        Ped me = PLAYER::PLAYER_PED_ID();
        if (g_myId < 0 || !me.valid() || DLC::GET_IS_LOADING_SCREEN_ACTIVE()) continue;
        Pose p;
        uint64_t t0 = nowMs();
        uint16_t id = nextToMake(me, t0, p);
        if (!id) continue;
        uint8_t kind = g_remotes[id].kind;
        uint64_t wanted = g_remotes[id].model, model = wanted;
        // A model that would not load twice: a plain one that does.
        if (g_remotes[id].spawnFails >= 2) model = kind == ENTITY_VEHICLE ? g_cfg.carFallback : g_cfg.model;
        Entity made;
        BOOL ok = kind == ENTITY_VEHICLE ? spawnVehicle(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &made)
                                         : spawnPed(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &made);
        uint64_t now = nowMs();
        ok = ok && made.valid();
        auto f = g_remotes.find(id);
        bool still = f != g_remotes.end() && !f->second.left && !f->second.spawned && f->second.kind == kind && f->second.model == wanted;
        if (!still) {
            if (ok) {
                Remote gone;
                gone.kind = kind, gone.ped = made, gone.spawned = true;
                deletePed(gone);
            }
            continue;
        }
        Remote& rm = f->second;
        if (!ok) {
            ++g_failed;
            ++rm.spawnFails;
            rm.nextSpawnTry = now + (rm.spawnFails >= 4 ? 60000 : 2000);
            if (g_failed <= 20) logf("crowd: %s %u: model 0x%016llX would not be made (%llu ms, try %d)", kind == ENTITY_VEHICLE ? "car" : "person",
                                     id, (unsigned long long)model, (unsigned long long)(now - t0), rm.spawnFails);
            continue;
        }
        ++g_made;
        g_madeMs += now - t0;
        if (kind == ENTITY_VEHICLE) {
            carMade(rm, made, wanted);
        } else {
            rm.ped = made;
            rm.spawned = true;
            rm.spawnedModel = wanted;
            rm.follow = follow::State{};
            rm.moodShown = 0, rm.moodAt = 0, rm.moodHow = held::Theirs{};
            rm.lastSeatTry = 0;
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
            ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
            PED::SET_PED_CAN_RAGDOLL(made, FALSE);
            PED::SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT(made, FALSE);
            ENTITY::SET_ENTITY_VISIBLE(made, TRUE);
            ENTITY::SET_ENTITY_ALPHA(made, 255, FALSE);
        }
        setState(id, rm, "made", now);
    }
}

// Every 10 s on the games that show copies: how many are told, made, how long they take and how far off they are.
void report(uint64_t now) {
    static uint64_t at = 0;
    if (now - at < 10000) return;
    at = now;
    int cars = 0, carsUp = 0, peds = 0, pedsUp = 0;
    double err = 0, worst = 0, sunk = 0;
    int low = 0, rideKnown = 0;
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || rm.left) continue;
        (rm.kind == ENTITY_VEHICLE ? cars : peds)++;
        if (!rm.spawned) continue;
        (rm.kind == ENTITY_VEHICLE ? carsUp : pedsUp)++;
        if (rm.kind == ENTITY_VEHICLE) {
            rideKnown += rm.carRide > 0.1f;
            low += rm.carSunk > 0.08f;
            sunk = std::max(sunk, static_cast<double>(rm.carSunk));
        }
        err += rm.lastErr;
        worst = std::max(worst, static_cast<double>(rm.lastErr));
    }
    if (!cars && !peds) return;
    int up = carsUp + pedsUp;
    logf("crowd: copies: %d of %d cars, %d of %d people | %.2f m off on average, worst %.2f | %d made, %llu ms each, %d failed | "
         "ride height told for %d, %d more than 8 cm low, the lowest %.2f m", carsUp, cars,
         pedsUp, peds, up ? err / up : 0.0, worst, g_made, (unsigned long long)(g_made ? g_madeMs / g_made : 0), g_failed, rideKnown, low, sunk);
}

}  // namespace crowd
