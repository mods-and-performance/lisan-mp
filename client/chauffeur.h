// The test player at the wheel of a car of ours ("rosa drive", bot/src/ride.rs). She has no map: this game drives her
// copy, as it drives its own traffic, along the roads and by the lights. To the marker on the map if there is one, else
// wherever the road goes. She drives only with us in the car; with us out, or on "rosa stop", the car stands.
// Only a car of our own: a real player who takes the wheel of one has it as theirs from then on (crowd.h).
//
// Included inside vimp.cpp's namespace, after crowd.h. In vimp.log: "chauffeur: ...".
#pragma once

namespace chauffeur {

constexpr float kSpeed = 17.f;                // m/s
constexpr uint32_t kStyle = 786603;           // GTA V's "normal": lanes, lights, other cars
constexpr uint32_t kPlainStyle = 786432;      // proven here on car copies
constexpr float kThereM = 25.f;
constexpr uint64_t kSeatedMs = 1500, kStuckMs = 25000;

enum Doing { STAND, TO_MARKER, WANDER };
struct State {
    Vehicle car;
    uint16_t who = 0;
    uint64_t since = 0;
    bool ours = false;         // the game told that she is the one who drives it
    int doing = -1;
    float to[2] = {};
    bool arrived = false;
    uint64_t orderAt = 0;
    float orderPos[2] = {};
    int way = 0, stuck = 0;
} g;
bool g_stop = false;

bool guardedWander(Entity who, Vehicle v, uint32_t style) {
    __try {
        TASK::TASK_VEHICLE_DRIVE_WANDER(who, v, kSpeed, style, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedGoTo(Entity who, Vehicle v, const Vector3& to, uint32_t style) {
    __try {
        TASK::TASK_VEHICLE_DRIVE_TO_COORD(who, v, to, kSpeed, 0, 0, style, 8.0f, -1.0f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool guardedMarker(float out[3]) {
    __try {
        if (!HUD::IS_WAYPOINT_ACTIVE()) return false;
        Vector3 at = MAP::_GET_WAYPOINT_COORDS();
        out[0] = at.x, out[1] = at.y, out[2] = at.z;
        return std::isfinite(at.x) && std::isfinite(at.y) && (at.x != 0 || at.y != 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// What is typed: "rosa stop" and "rosa drive" are for this game too.
void heard(std::string line) {
    for (auto& c : line) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (line == "rosa stop") g_stop = true;
    if (line == "rosa drive") g_stop = false, g.arrived = false, g.doing = -1;
}

void leave() {
    if (g.car.valid() && ENTITY::DOES_ENTITY_EXIST(g.car)) {
        if (g.ours) guardedFriendDriver(g.car, Entity{}, Ped{});  // the wheel is anyone's again
        logf("chauffeur: the wheel is free again");
    }
    g = State{};
}

void order(Entity who, Vehicle v, int doing, const float* to, const Vector3& at, uint64_t now) {
    bool ok;
    uint32_t style = g.way == 0 ? kStyle : kPlainStyle;
    if (doing == TO_MARKER) {
        ok = guardedGoTo(who, v, vec(to[0], to[1], to[2]), style);
    } else if (g.way < 2) {
        ok = guardedWander(who, v, style);
    } else {  // wandering does not work: a point down the road she faces
        float h = ENTITY::GET_ENTITY_HEADING(v);
        ok = guardedGoTo(who, v, vec(at.x - std::sin(h) * 500.f, at.y + std::cos(h) * 500.f, at.z), style);
    }
    g.orderAt = now, g.orderPos[0] = at.x, g.orderPos[1] = at.y;
    logf("chauffeur: told to %s, way %d%s", doing == TO_MARKER ? "drive to the marker" : "drive around", g.way, ok ? "" : ": FAILED (guarded)");
}

// Every frame, after crowd::frame.
void step(Ped me, uint64_t now) {
    if (g_myId < 0 || !me.valid()) { if (g.who) leave(); return; }
    Remote* her = nullptr;
    uint16_t id = 0;
    Vehicle car{};
    for (auto& [local, mv] : g_myVehicles) {
        if (!mv.net || !ENTITY::DOES_ENTITY_EXIST(mv.veh)) continue;
        for (auto& [pid, rm] : g_remotes)
            if (rm.kind == ENTITY_PLAYER && rm.spawned && !rm.left && rm.vehNet == mv.net && rm.seat < 0 && pedInSeat(mv.veh, -1) == rm.ped)
                her = &rm, id = pid, car = mv.veh;
    }
    if (!her) { if (g.who) leave(); return; }
    if (g.who != id || !(g.car == car)) {
        if (g.who) leave();
        g.who = id, g.car = car, g.since = now;
        g_stop = false;
        logf("chauffeur: %s sits at the wheel of our car", her->name.c_str());
    }
    if (now - g.since < kSeatedMs) return;
    if (!g.ours) {
        g.ours = guardedFriendDriver(car, her->ped, me);
        if (!g.ours) return;
    }
    bool aboard = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) && vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE) == car &&
                  !(pedInSeat(car, -1) == me);
    Vector3 at = ENTITY::GET_ENTITY_COORDS(car, FALSE);
    float to[3] = {};
    bool marker = guardedMarker(to);
    if (marker && g.arrived && std::hypot(to[0] - g.to[0], to[1] - g.to[1]) > 30.f) g.arrived = false;  // a new one
    if (!g.arrived && g.doing == TO_MARKER && std::hypot(at.x - g.to[0], at.y - g.to[1]) < kThereM) {
        g.arrived = true;
        logf("chauffeur: there");
        ui::notice(her->name, "here we are", kit::kOk);
    }
    int want = !aboard || g_stop || g.arrived ? STAND : marker ? TO_MARKER : WANDER;
    bool moved = want == TO_MARKER && g.doing == TO_MARKER && std::hypot(to[0] - g.to[0], to[1] - g.to[1]) > 5.f;
    if (want != g.doing || moved) {
        if (want == STAND) {
            TASK::CLEAR_PED_TASKS(her->ped, FALSE, FALSE);
            logf("chauffeur: stands (%s)", g.arrived ? "there" : g_stop ? "told to" : "we are not in the car");
        } else {
            VEHICLE::SET_VEHICLE_ENGINE_ON(car, TRUE, FALSE, TRUE);
            order(her->ped, car, want, to, at, now);
        }
        g.doing = want, g.to[0] = to[0], g.to[1] = to[1];
    }
    if (want == STAND) {  // the brake, then the handbrake too: not a skid from full speed
        pedals::Pedals p = pedals::hold(true);
        p.hand = ENTITY::GET_ENTITY_SPEED(car) < 1.5f;
        writePedals(car, p, false);
        return;
    }
    if (now - g.orderAt >= kStuckMs) {  // longer than a red light
        float went = std::hypot(at.x - g.orderPos[0], at.y - g.orderPos[1]);
        logf("chauffeur: %.0f m in %llu s, %.1f m/s now", went, (unsigned long long)((now - g.orderAt) / 1000), ENTITY::GET_ENTITY_SPEED(car));
        if (went < 5.f && g.stuck < 6) {
            ++g.stuck;
            g.way = (g.way + 1) % 3;
            order(her->ped, car, want, to, at, now);
        }
        g.orderAt = now, g.orderPos[0] = at.x, g.orderPos[1] = at.y;
    }
}

}  // namespace chauffeur
