// The same people and traffic for everyone (docs/CROWD.md). A game only fills the streets around its own player, so
// the server says whose game runs them where (server/src/streets.rs): players apart each run their own; together, one
// does (the one with crowd=host first) and the others keep theirs off. Only that game claims the people and cars.
//
// Included inside vimp.cpp's namespace, before population.h.
// Sharing: only while another player is here. Every 500 ms the people and cars near any player are listed; what the game
// has as a mission entity (clerks, a story's people, our copies, cars players took) is left out, and so are people
// indoors. crowd_cars (12) and crowd_peds (15, on foot) are the most shared at once; drivers come with their cars.
// Others: the copies are made by a script of their own (spawnerMain). Making one holds the script that asks for up
// to a second, and the main one must go on sending our pose and moving the others. Copies cannot be hurt.
// Taking one of those cars (ACT_CAR): getting in, its own game holds it still; in the driver's seat, its own game puts
// whoever is in it out, gives it up, and shows its car as the thief's from then on. The copy is the thief's own car.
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
    uint16_t car = 0;       // someone in a car: our number of it, and their seat
    int seat = -1;
    uint64_t lookAt = 0;    // when to read its clothes or paint (0: sent); how often that failed
    int lookFails = 0;
    uint64_t sentAt = 0;    // its pose
    uint64_t heldUntil = 0; // a car: someone gets in
    uint16_t twin = 0;      // crowd_twins: its copy here
    int32_t sentCar = -1;   // the VEHICLE node last sent (its car's net)
    float prev[3] = {};
    uint64_t prevT = 0;
    Ride ride;              // a car: how high it sits
    float dist = 0;         // to the nearest player, at the last look
    bool police = false;    // shared_police (police.h)
    uint64_t gun = 0, gunAt = 0;  // the one they hold, as told
    uint64_t diedAt = 0;    // shared dead this long (kDeadMs): the copies lie there too
};
constexpr uint64_t kDeadMs = 60000;
std::map<uint16_t, Mine> g_mine;
uint16_t g_next = kFirstLocal;
uint64_t g_lookAt = 0, g_sayAt = 0;
int g_seenPeds = 0, g_seenCars = 0;  // the last look: fit to share, before the limits
int g_looks = 0, g_noLooks = 0;      // clothes and paint read, and not
int g_carLooks = 0, g_carNoLooks = 0, g_pedLooks = 0, g_pedNoLooks = 0;

// How busy the streets are: percent, for cars and for people (proto/src/heist.rs CROWD_*). It is both how many the
// game puts there and how many are shared, so both see about the same. The cars: the chat's
// /cars, the menu, or crowd_traffic in vimp.ini. The people: only crowd_people in vimp.ini.
const char* const kLevelKeys[2] = {"crowd_traffic", "crowd_people"};
int g_level[2] = {-1, -1};
bool g_levelsTold = false;
int level(int what) {
    int& l = g_level[what & 1];
    if (l < 0) l = std::clamp(std::atoi(iniString(kLevelKeys[what & 1], "40").c_str()), 0, 100);
    return l;
}

bool hosting() {
    static const bool on = iniString("crowd", "0") == "host";
    return on;
}
// Whether this game's own people and traffic are on. A server that does not say (an older one): the host's only.
bool g_run = false;
uint64_t g_stoppedAt = 0;             // when they went off here (0: they never were on)
constexpr uint64_t kLeaveMs = 5000;  // allow the first remote copies to stream in before clearing
bool canRun() {
    static const bool off = iniString("crowd", "0") == "off";
    return hosting() || (!off && g_cfg.playersOnly && !freeroam::g.on);
}
bool running() { return canRun() && g_run; }
// After a WELCOME: ask the server to say (MSG_STREETS). Until it does, as an older one.
void askStreets() {
    g_run = hosting(), g_stoppedAt = 0;
    if (canRun()) sendBlob(11, {heist::ACT_STREETS, static_cast<uint8_t>(hosting() ? 1 : 0)});
}
void onStreets(bool own) {
    if (own != g_run) g_stoppedAt = own ? 0 : nowMs();
    g_run = own;
    logf("crowd: the streets around us are %s", own ? "our own game's" : "another player's: ours go off");
}
int limitOf(const char* key, const char* def, int top) { return std::clamp(std::atoi(iniString(key, def).c_str()), 0, top); }
void setLevel(int what, int percent) {
    if (what != 0 || percent < 0 || percent > 100 || percent == level(what)) return;
    g_level[what] = percent;
    if (!hosting()) return;
    logf("crowd: traffic %d%%", percent);
    settings::setKey(settings::iniPath(), kLevelKeys[what], std::to_string(percent));
}
// From the menu: through the server, so every game knows it and the one that shares its streets does it.
void askLevel(int what, int percent) {
    if (g_myId >= 0) sendBlob(11, {heist::ACT_CROWD, static_cast<uint8_t>(what), static_cast<uint8_t>(percent), 1});
    else setLevel(what, percent);
}

// crowd_twins=1 (a test with one PC): the first few shared ones get a copy here too, beside them, as another player
// would see it. Their numbers start here, where the server's never get.
constexpr uint16_t kTwins = 0xE000;
bool isTwin(uint16_t id) { return id >= kTwins && id < 0xFF00; }
void toTwin(const Mine& m, Item it) {
    if (!m.twin) return;
    it.net = m.twin;
    onItem(it, nowMs());
}
void tell(const Mine& m, uint8_t node, const std::vector<uint8_t>& d) {
    pushNode(m.net, node, d);
    if (!m.twin) return;
    Item it;
    it.kind = ITEM_NODE, it.node = node, it.data = d;
    if (node == NODE_VEHICLE) {
        auto car = g_mine.find(m.car);
        it.data = vehicleData(car != g_mine.end() ? car->second.twin : 0, m.seat);
    }
    toTwin(m, it);
}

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
        toTwin(it->second, g);
    }
    it = g_mine.erase(it);
}

// The server welcomed us anew: it has none of these any more.
void newSession() { g_mine.clear(), g_levelsTold = false; }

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

uint16_t localOf(Entity e) {
    for (auto& [l, m] : g_mine)
        if (m.e == e) return l;
    return 0;
}

bool ofAPlayer(Entity e, Ped me) {
    if (e == me) return true;
    for (auto& [id, rm] : g_remotes)
        if (rm.spawned && rm.ped == e) return true;
    return false;
}

// The game's police (police.h): how many the last look saw, and how many of those were left out as the story's.
int g_copsSeen = 0, g_copsMission = 0;
bool isPolice(Entity e) {
    constexpr uint32_t kCop = 0xA49E591C;  // joaat("COP"), seen in the recording
    return static_cast<uint32_t>(heist::guardedInt([&] { return static_cast<int>(PED::GET_PED_RELATIONSHIP_GROUP_HASH(e)); }, 0)) == kCop;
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
        // Another player's copy in a car we share: they ride in it, or are about to take it.
        if (in.valid() && (in == me || (ofAPlayer(in, me) && !localOf(e)))) return ++g_why.ours, false;
    }
    return true;
}

uint16_t share(Entity e, uint8_t kind, float dist, uint16_t car, int seat = -1) {
    if (g_mine.size() >= 220) return 0;  // the server takes 250 of one player's
    uint64_t model = modelOf(e);
    if (!model) model = modelKeyOf(e);
    if (!model) return 0;
    // The next number not still in use: past 60000 it starts again at kFirstLocal, where a long-lived share may
    // still hold one (reusing it would leave that entity on the server for good, never GONE).
    uint16_t local = 0;
    for (int tries = 0; tries < 512 && !local; ++tries) {
        uint16_t n = g_next;
        g_next = g_next >= 60000 ? kFirstLocal : static_cast<uint16_t>(g_next + 1);
        if (!g_mine.count(n)) local = n;
    }
    if (!local) return 0;
    Mine& m = g_mine[local];
    m = Mine{};
    m.e = e, m.kind = kind, m.model = model, m.dist = dist, m.car = car, m.seat = seat;
    m.lookAt = nowMs() + 800;
    Item c;
    c.kind = ITEM_CLAIM;
    c.local = local;
    c.entityKind = kind;
    g_relSend.push(c);
    return local;
}

constexpr int kMostCops = 16;  // on foot
bool anyWanted() {
    for (auto& [id, rm] : g_remotes)
        if (rm.kind == ENTITY_PLAYER && !rm.left && rm.stars > 0) return true;
    return false;
}

void look(Ped me, uint64_t now) {
    static const int mostCars = limitOf("crowd_cars", "50", 50), mostPeds = limitOf("crowd_peds", "40", 40);
    const int maxCars = std::min(mostCars, (level(0) + 1) / 2), maxPeds = std::min(mostPeds, (level(1) * 2 + 4) / 5);
    g_why = Why{};
    std::vector<Ped> centers{me};
    for (auto& [id, rm] : g_remotes)
        if (rm.kind == ENTITY_PLAYER && id != kMirrorId && rm.spawned && !rm.left) centers.push_back(rm.ped);
    std::vector<Vector3> players;
    for (auto& c : centers) players.push_back(ENTITY::GET_ENTITY_COORDS(c, FALSE));

    // What is near: people on foot, and cars (a driver's, and the parked ones).
    struct Found { Entity e, driver; float d; };
    std::vector<Found> peds, cars, cops;
    const bool police = g_cfg.sharedPolice && running() && (heist::g_law || heist::g_stars > 0 || anyWanted());
    if (police) g_copsSeen = g_copsMission = 0;
    std::vector<uint64_t> counted;  // two players may both be near one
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
            for (auto& f : cops) had = had || f.e == p;
            if (had) continue;
            bool cop = police && heist::guardedThere(p) && !ofAPlayer(p, me) && isPolice(p);
            if (cop && std::find(counted.begin(), counted.end(), p.b) == counted.end()) {
                counted.push_back(p.b);
                ++g_copsSeen, g_copsMission += ENTITY::IS_ENTITY_A_MISSION_ENTITY(p) != 0;
            }
            if (!fit(p, ENTITY_PED, me)) continue;
            if (PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE)) {
                Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, p, FALSE);  // GET_VEHICLE_PED_IS_USING
                if (v.valid()) addCar(v, pedInSeat(v, -1) == p ? Entity(p) : Entity{});
                continue;
            }
            (cop ? cops : peds).push_back({p, Entity{}, toPlayers(ENTITY::GET_ENTITY_COORDS(p, FALSE), players)});
        }
        Vehicle closeBy[128];
        int k = guardedNearbyCars(c, me.a, closeBy, 128);
        rawCars += std::max(0, k);
        for (int i = 0; i < k; ++i) addCar(closeBy[i], Entity{});
    }
    auto nearer = [](const Found& a, const Found& b) { return a.d < b.d; };
    std::sort(peds.begin(), peds.end(), nearer);
    std::sort(cars.begin(), cars.end(), nearer);
    std::sort(cops.begin(), cops.end(), nearer);
    g_seenPeds = static_cast<int>(peds.size()), g_seenCars = static_cast<int>(cars.size());

    // Let go: gone, dead, taken by a player or a script, too far; a driver whose car went or who got out.
    int nCars = 0, nPeds = 0, nCops = 0;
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
                if (m.car && !in) {  // got out: on foot from here
                    m.car = 0, m.sentCar = 0, m.seat = -1;
                    if (m.net) tell(m, NODE_VEHICLE, vehicleData(0, 0));
                }
                keep = m.car ? car != g_mine.end() && pedInSeat(car->second.e, m.seat) == m.e : !in;
            }
            if (!keep) { letGo(it); continue; }
            if (m.kind == ENTITY_VEHICLE) ++nCars;
            else if (!m.car) ++(m.police ? nCops : nPeds);
            ++it;
        }

    // Full, and something much nearer waits: the furthest one makes room (one a look, so copies do not flicker).
    auto makeRoom = [&](uint8_t kind, float d) {
        auto furthest = g_mine.end();
        for (auto it = g_mine.begin(); it != g_mine.end(); ++it)
            if (it->second.kind == kind && !it->second.car && !it->second.police && (furthest == g_mine.end() || it->second.dist > furthest->second.dist)) furthest = it;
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
        for (int s = 0; s < 3; ++s) {
            Entity in = pedInSeat(c.e, s);
            if (in.valid() && !ofAPlayer(in, me) && !localOf(in) && fit(in, ENTITY_PED, me)) share(in, ENTITY_PED, c.d, local, s);
        }
    }
    // The police besides the others on foot: a busy street must not keep them out.
    for (auto& c : cops) {
        if (c.d > kTakeM || nCops >= kMostCops) break;
        if (uint16_t had = localOf(c.e)) {
            Mine& m = g_mine[had];
            if (!m.police) m.police = true, m.told = false;  // got out of their car, or shared before
            continue;
        }
        if (uint16_t l = share(c.e, ENTITY_PED, c.d, 0)) g_mine[l].police = true, ++nCops;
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
             "left out: %d dead, %d players', %d the story's, %d indoors, %d in the air; looks read %d (cars %d, peds %d), not %d (cars %d, peds %d); this look took %llu ms",
             nCars, nPeds, g_mine.size(), withinCars, within, kTakeM, rawCars, rawPeds, g_why.dead, g_why.ours, g_why.mission,
             g_why.indoors, g_why.air, g_looks, g_carLooks, g_pedLooks, g_noLooks, g_carNoLooks, g_pedNoLooks, (unsigned long long)(nowMs() - now));
    }
}

// Every tick of ours (20 a second), from sendStage2's place: the host's side.
void hostStep(Ped me, uint64_t now) {
    if (g_myId < 0) return;
    if (!running()) {
        if (!g_mine.empty()) logf("crowd: follower, releasing %zu claims", g_mine.size());
        for (auto it = g_mine.begin(); it != g_mine.end();) letGo(it);
        return;
    }
    if (!me.valid()) return;
    if (hosting() && !g_levelsTold) {
        g_levelsTold = true;
        sendBlob(11, {heist::ACT_CROWD, 0, static_cast<uint8_t>(level(0)), 0});
    }
    static const bool twins = g_cfg.dev && iniString("crowd_twins", "0") == "1";
    bool others = twins;
    for (auto& [id, rm] : g_remotes) others = others || (rm.kind == ENTITY_PLAYER && id != kMirrorId && !rm.left);
    if (!others) {
        for (auto it = g_mine.begin(); it != g_mine.end();) letGo(it);
        return;
    }
    if (now - g_lookAt >= 500) {
        g_lookAt = now;
        perfspan::Span span(perfspan::g_look);
        look(me, now);
    }
    if (twins) {
        int cars = 0, feet = 0;
        for (auto& [local, m] : g_mine)
            if (m.twin && m.kind == ENTITY_VEHICLE) ++cars;
            else if (m.twin && !m.car) ++feet;
        for (auto& [local, m] : g_mine) {
            if (m.twin || !m.net) continue;
            if (m.car) {
                auto car = g_mine.find(m.car);
                if (car == g_mine.end() || !car->second.twin) continue;
            } else if (m.kind == ENTITY_VEHICLE ? cars++ >= 4 : feet++ >= 5) {
                continue;
            }
            m.twin = static_cast<uint16_t>(kTwins | (local & 0xFFF));
            m.told = false, m.sentAt = 0;  // all of it again, for the twin
            if (m.car) m.sentCar = -1;
            if (!m.lookAt) m.lookAt = now, m.lookFails = 0;
            Item it;
            it.kind = ITEM_ENTITY, it.entityKind = m.kind, it.owner = 0xFFFE;
            toTwin(m, it);
        }
    }
    bool looked = false;  // one a tick: reading clothes costs the game a little
    for (auto& [local, m] : g_mine) {
        if (!m.net || !ENTITY::DOES_ENTITY_EXIST(m.e)) continue;
        if (!m.told || (m.kind == ENTITY_VEHICLE && m.ride.news())) {
            std::vector<uint8_t> d(16, 0);
            std::memcpy(d.data(), &m.model, 8);
            d[8] = 1;         // APPEARANCE's second word: 1, the crowd's
            d[9] = m.police;  // and 1: police
            m.ride.put(d);
            tell(m, NODE_APPEARANCE, d);
            m.told = true;
        }
        if (m.police && now >= m.gunAt && !heist::guardedDead(m.e)) {
            m.gunAt = now + 500;
            uint64_t gun = heist::guardedWeapon(m.e);
            if (gun != m.gun) {
                m.gun = gun;
                std::vector<uint8_t> d(9, 0);
                std::memcpy(d.data(), &gun, 8);
                tell(m, NODE_WEAPON, d);
            }
        }
        if (m.lookAt && now >= m.lookAt && !looked) {
            looked = true;
            look::Paint paint;
            look::Clothes worn;
            bool ok = m.kind == ENTITY_VEHICLE ? clothes::painted(m.e, paint) : clothes::worn(m.e, worn);
            if (ok && m.kind == ENTITY_VEHICLE) tell(m, look::NODE_PAINT, look::pack(paint));
            else if (ok) {
                auto nodes = look::pack(worn);
                for (size_t i = 0; i < nodes.size(); ++i) tell(m, static_cast<uint8_t>(look::NODE_CLOTHES + i), nodes[i]);
            }
            (ok ? g_looks : g_noLooks)++;
            if (m.kind == ENTITY_VEHICLE) (ok ? g_carLooks : g_carNoLooks)++;
            else (ok ? g_pedLooks : g_pedNoLooks)++;
            m.lookAt = ok || ++m.lookFails >= 4 ? 0 : now + 2500;  // far off they have no clothes yet
        }
        if (m.car) {
            auto car = g_mine.find(m.car);
            int32_t net = car != g_mine.end() ? car->second.net : 0;
            if (net && net != m.sentCar) {
                tell(m, NODE_VEHICLE, vehicleData(static_cast<uint16_t>(net), m.seat));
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
        // Parked or standing: once a second will do. In a car: the car's poses are what counts.
        bool still = std::fabs(p.vel[0]) + std::fabs(p.vel[1]) + std::fabs(p.vel[2]) < 0.05f;
        if (now - m.sentAt < (still ? 1000u : m.car ? 200u : 0u)) continue;
        m.sentAt = now;
        if (m.twin) {
            auto t = g_remotes.find(m.twin);
            if (t != g_remotes.end()) {
                Pose q = p;
                float aside = m.kind == ENTITY_VEHICLE || m.car ? 3.5f : 1.3f;
                q.pos[0] += std::cos(p.heading) * aside, q.pos[1] += std::sin(p.heading) * aside;
                pushSample(t->second, g_clock.serverNow(now), q, 40);
                t->second.lastSeen = now;
            }
        }
        Writer w(MOVE);
        w.put<uint16_t>(m.net);
        w.put<uint32_t>(++g_seq);
        w.put<uint32_t>(g_clock.serverNow(now));
        w.pose(p);
        sendMsg(w);
    }
}

// The game that runs the streets keeps its people and traffic, as many as the levels say. From population::step, in place of
// players_only's clearing.
void density() {
    float cars = level(0) / 100.0f, people = level(1) / 100.0f;
    if (people < 1.0f) {
        PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(people);
        PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(people);
    }
    if (cars < 1.0f) {
        VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(cars);
        VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(cars);
        VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(cars);
    }
}

// ---- a car changes hands ------------------------------------------------------------------------------------------
// Cars that stay in this game while another player's claim for them is on its way: shown as theirs from then on.
struct Handed { uint16_t to, net; Vehicle v; uint64_t until; };
std::vector<Handed> g_handed;

void hand(uint16_t to, uint16_t net, Vehicle v, uint64_t ms) {
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    g_handed.push_back({to, net, v, nowMs() + ms});
}
// The car kept for player `owner`'s new car at `at`, if there is one.
Vehicle handed(uint16_t owner, const float at[3]) {
    for (auto it = g_handed.begin(); it != g_handed.end(); ++it) {
        if (it->to != owner || !ENTITY::DOES_ENTITY_EXIST(it->v)) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(it->v, FALSE);
        if (std::hypot(c.x - at[0], c.y - at[1]) > 40.0f) continue;
        Vehicle v = it->v;
        g_handed.erase(it);
        return v;
    }
    return Vehicle{};
}
// One of our shared cars (or one being handed over) by its entity number: a player who rides in it sits in the real one.
Vehicle carOf(uint16_t net) {
    for (auto& [l, m] : g_mine)
        if (m.net == net && m.kind == ENTITY_VEHICLE) return m.e;
    for (auto& h : g_handed)
        if (h.net == net) return h.v;
    return Vehicle{};
}
// A copy of a car whose owner no longer shares it, with that player at its door: they took it themselves.
// keep_for_taker=1: any player, not only its owner: the one whose copy sits in it, else the nearest within 6 m. When
// player B took player A's street car, everyone else's copy of it went and came back made anew once B's car arrived.
bool keptFor(uint16_t id, const Remote& rm) {
    if (!rm.crowd || rm.kind != ENTITY_VEHICLE || !rm.spawned || !ENTITY::DOES_ENTITY_EXIST(rm.ped)) return false;
    Vector3 a = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    uint16_t to = 0;
    float best = 6.0f;
    for (auto& [pid, p] : g_remotes) {
        if (p.kind != ENTITY_PLAYER || p.crowd || !p.spawned || !ENTITY::DOES_ENTITY_EXIST(p.ped)) continue;
        if (pid != rm.owner && !g_cfg.keepForTaker) continue;
        if (vh::invoke<Entity>(0xE5D157829F6B52FEull, p.ped, FALSE) == rm.ped) {  // GET_VEHICLE_PED_IS_USING: in it
            to = pid;
            break;
        }
        Vector3 b = ENTITY::GET_ENTITY_COORDS(p.ped, FALSE);
        float d = std::hypot(a.x - b.x, a.y - b.y);
        if (d <= best) best = d, to = pid;
    }
    if (!to) return false;
    if (to != rm.owner) logf("crowd: car %u: player %u took it from player %u: kept for them", id, to, rm.owner);
    hand(to, id, rm.ped, 5000);
    return true;
}

// Out of the car, at once, to the side of their seat.
void putOut(Entity who, Vehicle car, int seat) {
    if (people::orderable(who)) clothes::safe([&] { return TASK::CLEAR_PED_TASKS_IMMEDIATELY(who, FALSE, FALSE), 0; }, 0);
    Vector3 c = ENTITY::GET_ENTITY_COORDS(car, FALSE);
    float h = ENTITY::GET_ENTITY_HEADING(car), side = seat == -1 || seat == 1 ? -2.0f : 2.0f, back = seat > 0 ? -1.0f : 0.3f;
    ENTITY::SET_ENTITY_COORDS(who, vec(c.x + std::cos(h) * side - std::sin(h) * back, c.y + std::sin(h) * side + std::cos(h) * back, c.z), FALSE, FALSE,
                              FALSE, FALSE, -1.0f);
}
// MSG_CAR: player `by` gets into our car `net` (heist::CAR_REACH) or sits at its wheel (CAR_TAKEN).
void onCar(uint16_t by, uint16_t net, uint8_t what) {
    uint64_t now = nowMs();
    auto car = std::find_if(g_mine.begin(), g_mine.end(), [&](auto& x) { return x.second.net == net && x.second.kind == ENTITY_VEHICLE; });
    if (car == g_mine.end()) {  // a car we left standing: theirs, unless we sit in it
        auto own = std::find_if(g_myVehicles.begin(), g_myVehicles.end(), [&](auto& x) { return x.second.net == net; });
        if (what != heist::CAR_TAKEN || !net || own == g_myVehicles.end() || !ENTITY::DOES_ENTITY_EXIST(own->second.veh)) return;
        Vehicle v = own->second.veh;
        if (vh::invoke<Entity>(0xE5D157829F6B52FEull, PLAYER::PLAYER_PED_ID(), FALSE) == v) return;
        logf("crowd: player %u drives off in our own car %u: the car is theirs", by, net);
        hand(by, net, v, 15000);
        Item g;
        g.kind = ITEM_GONE, g.net = net;
        g_relSend.push(g);
        g_myVehicles.erase(own);
        return;
    }
    if (!ENTITY::DOES_ENTITY_EXIST(car->second.e)) return;
    if (what == heist::CAR_REACH) {
        if (car->second.heldUntil < now) logf("crowd: player %u gets into our car %u: held still", by, net);
        car->second.heldUntil = now + 4000;
        return;
    }
    uint16_t local = car->first;
    Vehicle v = car->second.e;
    int out = 0;
    for (auto& [l, m] : g_mine) {
        if (m.car != local || !ENTITY::DOES_ENTITY_EXIST(m.e)) continue;
        putOut(m.e, v, m.seat);
        bool drove = m.seat == -1;
        m.car = 0, m.seat = -1, m.sentCar = 0;
        tell(m, NODE_VEHICLE, vehicleData(0, 0));
        people::robbed(l, by, drove, now);
        ++out;
    }
    logf("crowd: player %u takes our car %u: %d put out, the car is theirs", by, net, out);
    hand(by, net, v, by == g_myId ? 1 : 15000);
    letGo(car);
}

// Every frame: the cars held still, the ones nobody claimed, and whether we are taking one ourselves.
void frame(Ped me, uint64_t now) {
    for (auto& [l, m] : g_mine)
        if (m.kind == ENTITY_VEHICLE && now < m.heldUntil && ENTITY::DOES_ENTITY_EXIST(m.e)) writePedals(m.e, pedals::hold(pedInSeat(m.e, -1).valid()), false);
    for (auto it = g_handed.begin(); it != g_handed.end();) {
        if (now < it->until) { ++it; continue; }
        if (ENTITY::DOES_ENTITY_EXIST(it->v) && !(me.valid() && vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE) == it->v)) {
            Remote gone;
            gone.kind = ENTITY_VEHICLE, gone.ped = it->v, gone.spawned = true;
            deletePed(gone);
        }
        it = g_handed.erase(it);
    }
    if (!me.valid()) return;
    bool in = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
    Entity v;
    if (in) {
        v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
        if (!v.valid() || !(pedInSeat(v, -1) == me)) return;
    } else {
        if (!PED::IS_PED_GETTING_INTO_A_VEHICLE(me) && !PED::IS_PED_JACKING(me)) return;
        v = clothes::safe([&] { return PED::GET_VEHICLE_PED_IS_ENTERING(me, FALSE); }, Entity{});
        if (!v.valid() || PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me) > -1) return;
    }
    for (auto& [id, rm] : g_remotes) {
        if (rm.kind != ENTITY_VEHICLE || !rm.spawned || !(rm.ped == v)) continue;
        if (!rm.crowd) {  // a player's own car: ours once we sit at its wheel and they do not
            bool driven = false;
            for (auto& [pid, pr] : g_remotes) driven = driven || (pr.kind == ENTITY_PLAYER && !pr.left && pr.vehNet == id && pr.seat < 0);
            if (!in || driven) return;
        }
        rm.takenAt = now;
        if (in && !rm.taken) {
            rm.taken = true, rm.toldTaken = 0;
            ENTITY::SET_ENTITY_INVINCIBLE(v, FALSE);
            logf("crowd: we sit at the wheel of car %u: ours from here", id);
        }
        if (now - rm.toldTaken < (in ? 700u : 1500u)) return;
        if (!in && !rm.toldTaken) logf("crowd: we get into car %u", id);
        rm.toldTaken = now;
        if (id >= 0xFF00) return;  // the mirror's: there is nobody to tell
        uint8_t what = in ? heist::CAR_TAKEN : heist::CAR_REACH;
        if (!isTwin(id)) return sendBlob(11, {heist::ACT_CAR, static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8), what});
        for (auto& [l, m] : g_mine)
            if (m.twin == id) return onCar(static_cast<uint16_t>(g_myId), m.net, what);
        rm.left = in;  // the one it is a copy of has gone
        return;
    }
}

// ---- the others: copies ---------------------------------------------------------------------------------------------
int g_made = 0, g_failed = 0;
uint64_t g_madeMs = 0;  // elapsed across the spawn's script yields: not the game's work alone
// Over the 10 s window (report): copies made, how long they waited in range first, the one being made now.
int g_winMade = 0;
uint64_t g_winWait = 0, g_winWaitMost = 0, g_winElapsedMost = 0;
uint16_t g_inFlight = 0;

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
    if (rm.police && !rm.dead && rm.mood != held::DEAD) applyWeapon(id, rm);
    if (people::show(id, rm, now)) return;  // gives up, fights or is dead (people.h)
    Vector3 cur = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    float dx = p.pos[0] - cur.x, dy = p.pos[1] - cur.y, dz = p.pos[2] - cur.z;
    rm.lastErr = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(p.flags & (F_FALL | F_VEHICLE)) && rm.stall.recover(now, cur.x, cur.y, std::hypot(dx, dy))) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, vec(p.pos[0], p.pos[1], p.pos[2]), FALSE, FALSE, FALSE, -1.0f);
        rm.follow = {};
        return;
    }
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

// Copies further off than this are not made, and past kHideM they go: another player's streets, far down the road, cost
// as much as ours.
constexpr float kShowM = 180.f, kHideM = 230.f;
int g_winHidden = 0;
void hideFar(Ped me, uint64_t now) {
    static uint64_t next = 0;
    if (now < next || !me.valid()) return;
    next = now + 500;
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || !rm.spawned || rm.left || rm.taken || isTwin(id) || !ENTITY::DOES_ENTITY_EXIST(rm.ped)) continue;
        Vector3 at = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
        if (std::hypot(at.x - mine.x, at.y - mine.y) < kHideM) continue;
        ++g_winHidden;
        deletePed(rm);
        rm.nextSpawnTry = now + 1000;
    }
}

// The next copy to make: the nearest to us; a driver only once its car is here.
uint16_t nextToMake(Ped me, uint64_t now, Pose& at) {
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    uint16_t best = 0;
    float bestD = 1e9f;
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || rm.spawned || rm.left || !rm.haveInfo) { rm.queuedAt = 0; continue; }
        // Measurement (report): a copy in range waits from here; which one is picked is as before.
        Pose p;
        if (!poseAt(rm, renderTime(rm, now), p)) continue;
        float d = std::hypot(p.pos[0] - mine.x, p.pos[1] - mine.y);
        if (d > kShowM) { rm.queuedAt = 0; continue; }
        if (!rm.queuedAt) rm.queuedAt = now;
        rm.queuedD = d;
        if (now < rm.nextSpawnTry) continue;
        if (rm.kind == ENTITY_PED && (p.flags & F_VEHICLE) && !vehicleFor(rm.vehNet).valid()) continue;
        // A car put down on top of us would throw us about.
        if (rm.kind == ENTITY_VEHICLE && d < 4.0f) continue;
        if (d < bestD) bestD = d, best = id, at = p;
    }
    return best;
}

// A script of its own (see the top). Spawns remote players and player vehicles first (so tick() never blocks on
// spawnPed/spawnVehicle), then nearest crowd copies. g_remotes may lose entries while a copy is being made, so every
// entry is looked up again after spawnPed/spawnVehicle returns.
void spawnerMain() {
    while (true) {
        WAIT(30);
        Ped me = PLAYER::PLAYER_PED_ID();
        if (!me.valid() || DLC::GET_IS_LOADING_SCREEN_ACTIVE()) continue;
        uint64_t t0 = nowMs();
        // Priority 1: non-crowd remote players (including mirror) and their vehicles.
        uint16_t priorityId = 0;
        for (int pass = 0; pass < 2 && !priorityId; ++pass) {
            uint8_t wantKind = pass == 0 ? ENTITY_PLAYER : ENTITY_VEHICLE;
            for (auto& [id, rm] : g_remotes) {
                if (rm.crowd || rm.spawned || rm.left || rm.kind != wantKind || t0 < rm.nextSpawnTry) continue;
                if (wantKind == ENTITY_PLAYER && !rm.haveInfo && t0 - rm.firstSeen < 2000) continue;
                if (wantKind == ENTITY_VEHICLE && !rm.haveInfo) continue;
                Pose tmp;
                if (!poseAt(rm, renderTime(rm, t0), tmp)) continue;
                priorityId = id;
                break;
            }
        }
        if (priorityId) {
            trySpawn(priorityId, t0);
            continue;
        }
        if (g_myId < 0) continue;
        if (heist::makeStandIn(me, t0)) continue;
        if (placed::spawnNext(t0)) continue;
        Pose p;
        uint16_t id = nextToMake(me, t0, p);
        if (!id) continue;
        uint8_t kind = g_remotes[id].kind;
        uint64_t wanted = g_remotes[id].model, model = wanted;
        uint64_t waitedSince = g_remotes[id].queuedAt;
        g_inFlight = id;
        // A model that would not load twice: a plain one that does.
        if (g_remotes[id].spawnFails >= 2) model = kind == ENTITY_VEHICLE ? g_cfg.carFallback : g_cfg.model;
        Entity made;
        BOOL ok = kind == ENTITY_VEHICLE ? spawnVehicle(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &made)
                                         : spawnPed(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &made);
        uint64_t now = nowMs();
        g_inFlight = 0;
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
        ++g_winMade;
        g_winElapsedMost = std::max<uint64_t>(g_winElapsedMost, now - t0);
        if (waitedSince && t0 >= waitedSince) {
            g_winWait += t0 - waitedSince;
            g_winWaitMost = std::max<uint64_t>(g_winWaitMost, t0 - waitedSince);
        }
        rm.queuedAt = 0;
        if (kind == ENTITY_VEHICLE) {
            carMade(rm, made, wanted);
        } else {
            rm.ped = made;
            rm.spawned = true;
            rm.spawnedModel = wanted;
            rm.follow = follow::State{};
            rm.moodShown = 0, rm.moodAt = 0, rm.moodHow = held::Theirs{};
            rm.lastSeatTry = 0;
            rm.weaponTried = rm.weaponGiven = 0, rm.weaponHandAt = rm.weaponCheckAt = 0;  // a new one has no gun yet
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
            ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
            PED::SET_PED_CAN_RAGDOLL(made, FALSE);
            PED::SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT(made, FALSE);
            clothes::beginLook(rm, now);
        }
        setState(id, rm, "made", now);
    }
}

// Every 10 s, the spawn queue as it stands (measurement for docs/SYNC-V2.md's scheduler work; nothing changes here):
// copies in range not made yet by why (ready, a driver waiting for its car, waiting to try again, being made now), the
// oldest wait overall and within 60 m, and over the window: made (how long they waited, elapsed per create) and hidden.
void queueReport(uint64_t now) {
    int ready = 0, onCar = 0, retry = 0, making = 0;
    uint64_t oldest = 0, oldestNear = 0;
    for (auto& [id, rm] : g_remotes) {
        if (!rm.crowd || rm.spawned || rm.left || !rm.queuedAt) continue;
        uint64_t age = now >= rm.queuedAt ? now - rm.queuedAt : 0;
        oldest = std::max(oldest, age);
        if (rm.queuedD <= 60.f) oldestNear = std::max(oldestNear, age);
        if (id == g_inFlight) ++making;
        else if (now < rm.nextSpawnTry) ++retry;
        else if (rm.kind == ENTITY_PED && rm.vehNet && !vehicleFor(rm.vehNet).valid()) ++onCar;
        else ++ready;
    }
    int queued = ready + onCar + retry + making;
    if (queued || g_winMade || g_winHidden)
        logf("crowd perf: queue %d (ready %d, on a car %d, retry %d, making %d), oldest %.1f s, within 60 m %.1f s | "
             "made %d, waited %.1f s on average, most %.1f s, elapsed per create most %llu ms | hidden %d",
             queued, ready, onCar, retry, making, oldest / 1000.0, oldestNear / 1000.0, g_winMade,
             g_winMade ? g_winWait / 1000.0 / g_winMade : 0.0, g_winWaitMost / 1000.0, (unsigned long long)g_winElapsedMost,
             g_winHidden);
    g_winMade = 0, g_winWait = g_winWaitMost = g_winElapsedMost = 0, g_winHidden = 0;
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
    queueReport(now);
    if (!cars && !peds) return;
    int up = carsUp + pedsUp;
    logf("crowd: copies: %d of %d cars, %d of %d people | %.2f m off on average, worst %.2f | %d made, %llu ms each, %d failed | "
         "ride height told for %d, %d more than 8 cm low, the lowest %.2f m (ms each: elapsed, across script waits)", carsUp, cars,
         pedsUp, peds, up ? err / up : 0.0, worst, g_made, (unsigned long long)(g_made ? g_madeMs / g_made : 0), g_failed, rideKnown, low, sunk);
}

}  // namespace crowd
