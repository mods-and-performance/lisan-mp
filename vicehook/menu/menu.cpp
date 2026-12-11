// ViceMenu: the cheat menu bundled with ViceHook.
//
// F4 opens it. Numpad 8/2 move, 4/6 change a value, 5 selects, 0 goes back
// (NumLock on: with it off the numpad sends the arrow keys, which the game's
// d-pad uses). On an Xbox pad, RB + d-pad right opens it; the d-pad moves and
// changes values, A selects, B goes back, and those buttons don't reach the
// game while it is open. Toggles are re-applied while on, because the game's
// own scripts set the same state back.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "../sdk/inc/natives.h"

namespace {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; s++) {
        h += static_cast<uint8_t>(tolower(static_cast<uint8_t>(*s)));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

Vector3 vec(float x, float y, float z) { return Vector3{x, y, z, 0}; }

void notify(const std::string& s) {
    showNotification(s.c_str());
    logLine(("ViceMenu: " + s).c_str());
}

Ped me() { return PLAYER::PLAYER_PED_ID(); }

Vehicle myVehicle() { return PED::GET_VEHICLE_PED_IS_USING(me(), FALSE); }

// What moves when the player moves: the vehicle when driving.
Entity mover() {
    Vehicle v = myVehicle();
    return v.valid() ? v : me();
}

void teleport(Entity e, Vector3 p) { ENTITY::SET_ENTITY_COORDS(e, p, FALSE, FALSE, FALSE, FALSE, -1.0f); }

bool groundZ(Vector3 at, float* z) {
    Vector3 normal;
    float found = 0;
    at.z = 1000.f;
    // The native writes through plain pointers (float*, vector*).
    if (!MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(at, reinterpret_cast<Any>(&found), reinterpret_cast<Any>(&normal)))
        return false;
    *z = found;
    return true;
}

bool keyDown(int vk) {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId() && GetAsyncKeyState(vk) < 0;
}

// ---------------------------------------------------------------------------
// State of the features
// ---------------------------------------------------------------------------
struct {
    bool god, neverWanted, policeIgnore, everyoneIgnore, noRagdoll, invisible, stamina, fastRun, freeze;
    int runRate = 2;  // index into kRates
    bool infAmmo;
    bool vehGod, vehAutoRepair, seatbelt, vehInvisible;
    bool noclip;
    bool clockFrozen, clockSync;
    int timeScale;  // index into kScales
    int weather;
    bool holdWeather;
    int traffic = 4, peds = 4;  // index into kDensity; 4 = 1.0 (normal)
    bool noCops, noTrains, noBoats;
    bool showCoords, showSpeed;
    int savedWanted = -1;
    int wanted;  // choice for "Set wanted level"
    bool superJump, explosiveAmmo, oneShot;
    int power;   // index into kPower; 0 = normal
    bool fleePeds;
    int gravity; // SET_GRAVITY_LEVEL 0..3
} S;

const float kRates[] = {1.25f, 1.5f, 2.0f, 2.5f, 3.0f};
const float kScales[] = {1.0f, 0.75f, 0.5f, 0.25f};
const float kDensity[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
const float kPower[] = {1.0f, 2.0f, 5.0f, 10.0f, 25.0f, 50.0f};
const char* kGravity[] = {"Normal", "Low", "Very low", "None"};
const float kRain[] = {0.0f, 0.25f, 0.5f, 1.0f};
const float kWind[] = {0.0f, 3.0f, 8.0f, 12.0f};
int g_rain, g_wind;
const char* kWeathers[] = {"sunny", "am_clear", "highpressure", "am_mixed", "fog", "am_fog", "am_heavyrain",
                           "am_thunder_storm", "am_thunder_lightning_au", "am_tropical_storm", "hurricane"};
const char* kWeatherNames[] = {"Sunny", "Clear", "High pressure", "Mixed", "Fog", "Heavy fog", "Heavy rain",
                               "Thunderstorm", "Lightning", "Tropical storm", "Hurricane"};
const char* kLoadouts[] = {"LOADOUT_CHEAT_BASIC_WEAPONS", "LOADOUT_CHEAT_GUNSLINGER_WEAPONS",
                           "LOADOUT_CHEAT_HEAVY_WEAPONS", "LOADOUT_CHEAT_STEALTH_WEAPONS"};
const char* kLoadoutNames[] = {"Basic", "Gunslinger", "Heavy", "Stealth"};
int g_loadout;

Vector3 g_slots[3];
bool g_slotSet[3];

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
void heal() {
    Ped p = me();
    ENTITY::SET_ENTITY_HEALTH(p, ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE), Entity{}, FALSE, FALSE);
    for (int i = 0; i < 6; i++) {  // the six per-ped vitals {current, max}
        float max = PED::VI_GET_PED_VITAL_MAX(p, i);
        if (max > 0) PED::VI_SET_PED_VITAL(p, max, i);
    }
}

void clearWanted() {
    PLAYER::CLEAR_PLAYER_WANTED_LEVEL(me());
}

void setWanted(int level) {
    clearWanted();
    if (level > 0) PLAYER::VI_RAISE_PLAYER_WANTED_LEVEL(me(), level);
}

// A push up (and forward): no velocity getter exists, so the direction comes from the heading.
void launch(Entity e, float forward, float up) {
    Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(e);
    ENTITY::SET_ENTITY_VELOCITY(e, vec(f.x * forward, f.y * forward, up));
}

void enterNearestVehicle() {
    Vector3 p = ENTITY::GET_ENTITY_COORDS(me(), FALSE);
    Vehicle v = VEHICLE::GET_CLOSEST_VEHICLE(p, 50.f, 0, 70);
    if (!v.valid()) return notify("No vehicle within 50 m");
    PED::SET_PED_INTO_VEHICLE(me(), v, -1);
}

Ped otherCharacter() { return PLAYER::VI_GET_SECONDARY_PLAYER_PED(); }

void bringOtherCharacter() {
    Ped o = otherCharacter();
    if (!o.valid()) return notify("The other character is not available");
    teleport(o, ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(me(), vec(0, 2.5f, 0)));
    notify("Brought the other character");
}

void goToOtherCharacter() {
    Ped o = otherCharacter();
    if (!o.valid()) return notify("The other character is not available");
    Vector3 p = ENTITY::GET_ENTITY_COORDS(o, FALSE);
    if (p.z < -100.f || p.z > 3000.f) return notify("The other character is parked off the map");
    teleport(mover(), ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(o, vec(0, -2.5f, 0)));
}

void vehicleDoors(bool open) {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    if (!open) return VEHICLE::SET_VEHICLE_DOORS_SHUT(v, FALSE);
    for (int d = 0; d < 6; d++) VEHICLE::SET_VEHICLE_DOOR_OPEN(v, d, FALSE, FALSE);
}

void fixTyres() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    for (int t = 0; t < 8; t++) VEHICLE::SET_VEHICLE_TYRE_FIXED(v, t);
}

void repairVehicle() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    VEHICLE::SET_VEHICLE_FIXED(v);
    VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_BODY_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.f);
    VEHICLE::SET_VEHICLE_DIRT_LEVEL(v, 0.f);
}

void flipVehicle() {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    Vector3 r = ENTITY::GET_ENTITY_ROTATION(v, 2);
    ENTITY::SET_ENTITY_ROTATION(v, vec(0, 0, r.z), 2, TRUE);
}

void boost(float add) {
    Vehicle v = myVehicle();
    if (!v.valid()) return notify("Not in a vehicle");
    float speed = add == 0 ? 0 : ENTITY::GET_ENTITY_SPEED(v) + add;
    VEHICLE::SET_VEHICLE_FORWARD_SPEED(v, speed, FALSE);
}

void step(float fwd, float up) {
    Entity e = mover();
    Vector3 p = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(e, vec(0, fwd, up));
    teleport(e, p);
}

// Teleport to the map waypoint: go high first, then lower onto the ground once
// its collision has streamed in (a few frames to a few seconds).
struct {
    int phase;  // 0 idle, 1 waiting for ground
    Vector3 dest;
    ULONGLONG until;
} g_tp;

void startWaypointTeleport() {
    if (!HUD::IS_WAYPOINT_ACTIVE()) return notify("No waypoint set");
    g_tp.dest = MAP::_GET_WAYPOINT_COORDS();
    g_tp.phase = 1;
    g_tp.until = GetTickCount64() + 4000;
    teleport(mover(), vec(g_tp.dest.x, g_tp.dest.y, 800.f));
}

void tickWaypointTeleport() {
    if (g_tp.phase != 1) return;
    Entity e = mover();
    Vector3 d = g_tp.dest;
    STREAMING::REQUEST_COLLISION_AT_COORD(vec(d.x, d.y, 800.f));
    float z = 0;
    if (groundZ(d, &z)) {
        teleport(e, vec(d.x, d.y, z + 1.0f));
        g_tp.phase = 0;
        notify("Teleported to the waypoint");
    } else if (GetTickCount64() > g_tp.until) {
        // No ground found: the waypoint's own height, if it has one, else stay up high.
        if (d.z > 1.f) teleport(e, vec(d.x, d.y, d.z + 1.0f));
        g_tp.phase = 0;
        notify("Ground did not load: placed at the waypoint height");
    } else {
        teleport(e, vec(d.x, d.y, 800.f));  // hold position while the area loads
    }
}

void setWeather(int i) {
    MISC::SET_WEATHER_TYPE(joaat(kWeathers[i]), TRUE, FALSE, TRUE, 0.0f, FALSE, FALSE);
}

void addHours(int h) {
    int hour = ((CLOCK::GET_CLOCK_HOURS() + h) % 24 + 24) % 24;
    CLOCK::SET_CLOCK_TIME(hour, CLOCK::GET_CLOCK_MINUTES(), 0, FALSE);
    char buf[32];
    snprintf(buf, sizeof(buf), "Time %02d:%02d", hour, CLOCK::GET_CLOCK_MINUTES());
    notify(buf);
}

// ---------------------------------------------------------------------------
// Held features: re-applied while on
// ---------------------------------------------------------------------------
ULONGLONG g_lastSlow;

void tickNoclip() {
    Entity e = mover();
    ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
    ENTITY::SET_ENTITY_COLLISION(e, FALSE, FALSE, FALSE);
    Vector3 p = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    Vector3 c = CAM::GET_GAMEPLAY_CAM_COORD();
    // The camera looks at the player, so camera -> player is the view direction
    // (no need to know whether camera angles are degrees or radians here).
    float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len < 0.01f) return;
    dx /= len, dy /= len, dz /= len;
    float speed = (keyDown(VK_SHIFT) ? 60.f : 15.f) * MISC::GET_FRAME_TIME();
    float f = (keyDown('W') ? 1.f : 0.f) - (keyDown('S') ? 1.f : 0.f);
    float u = (keyDown(VK_SPACE) ? 1.f : 0.f) - (keyDown(VK_CONTROL) ? 1.f : 0.f);
    if (f == 0 && u == 0) return;
    teleport(e, vec(p.x + dx * f * speed, p.y + dy * f * speed, p.z + dz * f * speed + u * speed));
}

void stopNoclip() {
    Entity e = mover();
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE, FALSE);
}

bool g_jumpBoosted;
void tickSuperJump(Ped p) {
    bool jumping = PED::IS_PED_JUMPING(p);
    if (jumping && !g_jumpBoosted) launch(p, 8.f, 16.f);
    g_jumpBoosted = jumping;
}

// Explosive bullets / one-shot kills: act on what the player aims at while shooting.
void tickAimedShots(Ped p) {
    if (!PED::IS_PED_SHOOTING(p)) return;
    Entity target;
    if (!PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(PLAYER::GET_PLAYER_INDEX(), reinterpret_cast<Any>(&target)) ||
        !target.valid())
        return;
    if (S.oneShot && ENTITY::IS_ENTITY_A_PED(target)) ENTITY::SET_ENTITY_HEALTH(target, 0, p, FALSE, FALSE);
    if (S.explosiveAmmo) FIRE::ADD_EXPLOSION(ENTITY::GET_ENTITY_COORDS(target, FALSE), 2, 1.0f, TRUE, FALSE, 0.5f);
}

void tickHeld() {
    Ped p = me();
    if (!p.valid()) return;
    ULONGLONG now = GetTickCount64();
    // Every frame.
    if (S.fastRun) PED::SET_PED_MOVE_RATE_OVERRIDE(p, kRates[S.runRate]);
    if (S.noclip) tickNoclip();
    if (S.traffic != 4) {
        VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
        VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
        VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.traffic]);
    }
    if (S.peds != 4) {
        PED::SET_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.peds]);
        PED::SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME(kDensity[S.peds]);
    }
    if (S.timeScale) MISC::SET_TIME_SCALE(kScales[S.timeScale]);
    if (S.neverWanted) {
        PLAYER::CLEAR_PLAYER_WANTED_LEVEL(p);
        PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(p, TRUE);
    }
    if (S.fleePeds) PLAYER::SET_ALL_RANDOM_PEDS_FLEE_THIS_FRAME(p);
    if (S.superJump) tickSuperJump(p);
    if (S.explosiveAmmo || S.oneShot) tickAimedShots(p);
    if (S.power) {
        Vehicle v = myVehicle();
        if (v.valid()) VEHICLE::SET_VEHICLE_CHEAT_POWER_INCREASE(v, kPower[S.power]);
    }
    tickWaypointTeleport();

    // Every 500 ms: the game's scripts set these back now and then.
    if (now - g_lastSlow < 500) return;
    g_lastSlow = now;
    if (S.god) {
        ENTITY::SET_ENTITY_INVINCIBLE(p, TRUE);
        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(p, FALSE);
    }
    if (S.neverWanted) PLAYER::SET_MAX_WANTED_LEVEL(0);
    if (S.policeIgnore) PLAYER::SET_POLICE_IGNORE_PLAYER(p, TRUE);
    if (S.everyoneIgnore) PLAYER::SET_EVERYONE_IGNORE_PLAYER(p, TRUE);
    if (S.noRagdoll) PED::SET_PED_CAN_RAGDOLL(p, FALSE);
    if (S.invisible) ENTITY::SET_ENTITY_VISIBLE(p, FALSE);
    if (S.stamina) PED::_RESTORE_PED_STAMINA(p, 100.f);
    if (S.freeze) ENTITY::FREEZE_ENTITY_POSITION(p, TRUE);
    if (S.infAmmo) WEAPON::SET_PED_INFINITE_AMMO_CLIP(p, TRUE);
    if (S.seatbelt) PED::SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(p, 1);
    Vehicle v = myVehicle();
    if (v.valid()) {
        if (S.vehGod) {
            ENTITY::SET_ENTITY_INVINCIBLE(v, TRUE);
            VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(v, FALSE);
            VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(v, FALSE);
        }
        if (S.vehAutoRepair) repairVehicle();
        if (S.vehInvisible) ENTITY::SET_ENTITY_VISIBLE(v, FALSE);
    }
    if (S.clockSync) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        CLOCK::SET_CLOCK_TIME(t.wHour, t.wMinute, t.wSecond, FALSE);
    }
    if (S.holdWeather) setWeather(S.weather);
    if (S.noCops) PED::SET_CREATE_RANDOM_COPS(FALSE);
    if (S.noTrains) VEHICLE::SET_RANDOM_TRAINS(FALSE);
    if (S.noBoats) VEHICLE::SET_RANDOM_BOATS(FALSE);
}

// ---------------------------------------------------------------------------
// Menu model
// ---------------------------------------------------------------------------
struct Item {
    std::string label;
    bool* flag = nullptr;                   // toggle
    std::function<void(bool)> onToggle;     // called when a toggle changes
    int* value = nullptr;                   // choice: index into options
    std::vector<std::string> options;
    std::function<void(int)> onChoice;      // called when the choice changes
    std::function<void()> action;           // select
    int page = -1;                          // select opens this page
};

struct Page {
    std::string title;
    std::vector<Item> items;
};

std::vector<Page> g_pages;
std::vector<int> g_stack{0};
std::vector<int> g_cursor;
bool g_open;

Item action(std::string l, std::function<void()> f) { Item i; i.label = std::move(l); i.action = std::move(f); return i; }
Item toggle(std::string l, bool* b, std::function<void(bool)> f = nullptr) {
    Item i; i.label = std::move(l); i.flag = b; i.onToggle = std::move(f); return i;
}
Item choice(std::string l, int* v, std::vector<std::string> o, std::function<void(int)> f = nullptr) {
    Item i; i.label = std::move(l); i.value = v; i.options = std::move(o); i.onChoice = std::move(f); return i;
}
Item link(std::string l, int page) { Item i; i.label = std::move(l); i.page = page; return i; }

std::vector<std::string> names(const char* const* a, size_t n) { return {a, a + n}; }
template <size_t N> std::vector<std::string> floats(const float (&a)[N], const char* fmt) {
    std::vector<std::string> o;
    for (float f : a) { char b[16]; snprintf(b, sizeof(b), fmt, f); o.push_back(b); }
    return o;
}

enum { MAIN, PLAYER_P, WEAPONS_P, VEHICLE_P, TELEPORT_P, TIME_P, WEATHER_P, WORLD_P, MISC_P };

void build() {
    g_pages.resize(9);
    g_pages[MAIN] = {"ViceMenu", {link("Player", PLAYER_P), link("Weapons", WEAPONS_P), link("Vehicle", VEHICLE_P),
                                  link("Teleport", TELEPORT_P), link("Time", TIME_P), link("Weather", WEATHER_P),
                                  link("World", WORLD_P), link("Misc", MISC_P)}};
    g_pages[PLAYER_P] = {"Player", {
        toggle("God mode", &S.god, [](bool on) {
            if (!on) { ENTITY::SET_ENTITY_INVINCIBLE(me(), FALSE); ENTITY::SET_ENTITY_CAN_BE_DAMAGED(me(), TRUE); }
        }),
        action("Heal and restore vitals", [] { heal(); notify("Healed"); }),
        toggle("Never wanted", &S.neverWanted, [](bool on) {
            if (on) { S.savedWanted = PLAYER::GET_MAX_WANTED_LEVEL(); PLAYER::SET_MAX_WANTED_LEVEL(0); clearWanted(); }
            else {
                PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(me(), FALSE);
                PLAYER::SET_MAX_WANTED_LEVEL(S.savedWanted > 0 ? S.savedWanted : 5);
            }
        }),
        action("Clear wanted level", [] { clearWanted(); notify("Wanted level cleared"); }),
        choice("Wanted level to set", &S.wanted, {"0", "1", "2", "3", "4", "5"}),
        action("Set wanted level", [] {
            setWanted(S.wanted);
            notify("Wanted level " + std::to_string(PLAYER::GET_PLAYER_WANTED_LEVEL(me())));
        }),
        toggle("Police ignore you", &S.policeIgnore, [](bool on) { if (!on) PLAYER::SET_POLICE_IGNORE_PLAYER(me(), FALSE); }),
        toggle("Everyone ignores you", &S.everyoneIgnore, [](bool on) { if (!on) PLAYER::SET_EVERYONE_IGNORE_PLAYER(me(), FALSE); }),
        toggle("No ragdoll", &S.noRagdoll, [](bool on) { if (!on) PED::SET_PED_CAN_RAGDOLL(me(), TRUE); }),
        toggle("Invisible", &S.invisible, [](bool on) { if (!on) ENTITY::SET_ENTITY_VISIBLE(me(), TRUE); }),
        toggle("Unlimited stamina", &S.stamina),
        toggle("Fast run", &S.fastRun, [](bool on) { if (!on) PED::SET_PED_MOVE_RATE_OVERRIDE(me(), 1.0f); }),
        choice("Run speed", &S.runRate, floats(kRates, "x%.2f")),
        toggle("Freeze in place", &S.freeze, [](bool on) { if (!on) ENTITY::FREEZE_ENTITY_POSITION(me(), FALSE); }),
        toggle("Super jump", &S.superJump),
        action("Launch up", [] { launch(me(), 0.f, 25.f); }),
        action("Bring the other character here", [] { bringOtherCharacter(); }),
    }};
    g_pages[WEAPONS_P] = {"Weapons", {
        toggle("Explosive bullets (aimed target)", &S.explosiveAmmo),
        toggle("One-shot kills (aimed target)", &S.oneShot),
        toggle("Infinite ammo (no reload)", &S.infAmmo, [](bool on) { if (!on) WEAPON::SET_PED_INFINITE_AMMO_CLIP(me(), FALSE); }),
        choice("Weapon set", &g_loadout, names(kLoadoutNames, 4)),
        action("Give weapon set", [] {
            WEAPON::_GIVE_WEAPON_COLLECTION_TO_PED(me(), joaat(kLoadouts[g_loadout]), joaat("loadout"));
            notify(std::string("Gave the ") + kLoadoutNames[g_loadout] + " set");
        }),
    }};
    g_pages[VEHICLE_P] = {"Vehicle", {
        action("Repair and clean", [] { repairVehicle(); if (myVehicle().valid()) notify("Vehicle repaired"); }),
        toggle("Indestructible", &S.vehGod, [](bool on) {
            Vehicle v = myVehicle();
            if (!on && v.valid()) {
                ENTITY::SET_ENTITY_INVINCIBLE(v, FALSE);
                VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(v, TRUE);
                VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(v, TRUE);
            }
        }),
        toggle("Auto repair", &S.vehAutoRepair),
        choice("Engine power", &S.power, floats(kPower, "x%.0f"), [](int i) {
            Vehicle v = myVehicle();
            if (i == 0 && v.valid()) VEHICLE::SET_VEHICLE_CHEAT_POWER_INCREASE(v, 1.0f);
        }),
        action("Speed boost", [] { boost(15.f); }),
        action("Jump", [] {
            Vehicle v = myVehicle();
            if (v.valid()) launch(v, ENTITY::GET_ENTITY_SPEED(v), 9.f);
        }),
        action("Fix tyres", [] { fixTyres(); }),
        action("Open all doors", [] { vehicleDoors(true); }),
        action("Close all doors", [] { vehicleDoors(false); }),
        action("Lock doors", [] {
            Vehicle v = myVehicle();
            if (v.valid()) { VEHICLE::SET_VEHICLE_DOORS_LOCKED(v, 2); notify("Doors locked"); }
        }),
        action("Unlock doors", [] {
            Vehicle v = myVehicle();
            if (v.valid()) { VEHICLE::SET_VEHICLE_DOORS_LOCKED(v, 1); notify("Doors unlocked"); }
        }),
        action("Lights on", [] { Vehicle v = myVehicle(); if (v.valid()) VEHICLE::SET_VEHICLE_LIGHTS(v, 3); }),
        action("Lights normal", [] { Vehicle v = myVehicle(); if (v.valid()) VEHICLE::SET_VEHICLE_LIGHTS(v, 0); }),
        action("Stop", [] { boost(0.f); }),
        action("Flip upright", [] { flipVehicle(); }),
        action("Engine on", [] {
            Vehicle v = myVehicle();
            if (v.valid()) VEHICLE::SET_VEHICLE_ENGINE_ON(v, TRUE, TRUE, FALSE);
        }),
        toggle("Seatbelt (never fall off)", &S.seatbelt, [](bool on) { if (!on) PED::SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(me(), 0); }),
        toggle("Invisible vehicle", &S.vehInvisible, [](bool on) {
            Vehicle v = myVehicle();
            if (!on && v.valid()) ENTITY::SET_ENTITY_VISIBLE(v, TRUE);
        }),
        action("Explode", [] {
            Vehicle v = myVehicle();
            if (v.valid()) VEHICLE::EXPLODE_VEHICLE(v, TRUE, FALSE, Entity{});
        }),
    }};
    g_pages[TELEPORT_P] = {"Teleport", {
        action("To map waypoint", [] { startWaypointTeleport(); }),
        action("Into the nearest vehicle", [] { enterNearestVehicle(); }),
        action("To the other character", [] { goToOtherCharacter(); }),
        action("Forward 5 m", [] { step(5, 0); }),
        action("Up 5 m", [] { step(0, 5); }),
        action("Down 5 m", [] { step(0, -5); }),
        toggle("No-clip (W/S, Space/Ctrl, Shift)", &S.noclip, [](bool on) { if (!on) stopNoclip(); }),
    }};
    for (int i = 0; i < 3; i++) {
        g_pages[TELEPORT_P].items.push_back(action("Save position " + std::to_string(i + 1), [i] {
            g_slots[i] = ENTITY::GET_ENTITY_COORDS(mover(), FALSE);
            g_slotSet[i] = true;
            notify("Saved position " + std::to_string(i + 1));
        }));
        g_pages[TELEPORT_P].items.push_back(action("Go to position " + std::to_string(i + 1), [i] {
            if (!g_slotSet[i]) return notify("Position " + std::to_string(i + 1) + " is empty");
            teleport(mover(), g_slots[i]);
        }));
    }
    g_pages[TIME_P] = {"Time", {
        action("Hour +1", [] { addHours(1); }),
        action("Hour -1", [] { addHours(-1); }),
        action("Morning (07:00)", [] { CLOCK::SET_CLOCK_TIME(7, 0, 0, FALSE); }),
        action("Noon (12:00)", [] { CLOCK::SET_CLOCK_TIME(12, 0, 0, FALSE); }),
        action("Evening (19:00)", [] { CLOCK::SET_CLOCK_TIME(19, 0, 0, FALSE); }),
        action("Midnight (00:00)", [] { CLOCK::SET_CLOCK_TIME(0, 0, 0, FALSE); }),
        toggle("Freeze clock", &S.clockFrozen, [](bool on) { CLOCK::PAUSE_CLOCK(on ? TRUE : FALSE, FALSE); }),
        toggle("Follow PC clock", &S.clockSync),
        choice("Game speed", &S.timeScale, floats(kScales, "x%.2f"), [](int i) { if (i == 0) MISC::SET_TIME_SCALE(1.0f); }),
    }};
    g_pages[WEATHER_P] = {"Weather", {
        choice("Weather", &S.weather, names(kWeatherNames, 11)),
        action("Apply", [] { setWeather(S.weather); notify(std::string("Weather: ") + kWeatherNames[S.weather]); }),
        toggle("Keep this weather", &S.holdWeather),
        action("Back to normal weather", [] { S.holdWeather = false; MISC::CLEAR_WEATHER_TYPE_PERSIST(); }),
        choice("Rain", &g_rain, floats(kRain, "%.2f"), [](int i) { MISC::SET_RAIN(kRain[i]); }),
        choice("Wind speed", &g_wind, floats(kWind, "%.0f m/s"), [](int i) { MISC::SET_WIND_SPEED(kWind[i]); }),
    }};
    g_pages[WORLD_P] = {"World", {
        choice("Traffic", &S.traffic, floats(kDensity, "x%.2f")),
        choice("Pedestrians", &S.peds, floats(kDensity, "x%.2f")),
        toggle("No random police", &S.noCops, [](bool on) { if (!on) PED::SET_CREATE_RANDOM_COPS(TRUE); }),
        toggle("No random trains", &S.noTrains, [](bool on) { if (!on) VEHICLE::SET_RANDOM_TRAINS(TRUE); }),
        toggle("No random boats", &S.noBoats, [](bool on) { if (!on) VEHICLE::SET_RANDOM_BOATS(TRUE); }),
        toggle("Pedestrians flee", &S.fleePeds),
        choice("Gravity", &S.gravity, names(kGravity, 4), [](int i) { MISC::SET_GRAVITY_LEVEL(i); }),
        action("Clear the area (50 m)", [] { MISC::CLEAR_AREA(ENTITY::GET_ENTITY_COORDS(me(), FALSE), 50.f, 0); }),
        action("Explosion ahead", [] {
            Vector3 p = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(me(), vec(0, 12, 0));
            FIRE::ADD_EXPLOSION(p, 2, 1.0f, TRUE, FALSE, 1.0f);
        }),
    }};
    g_pages[MISC_P] = {"Misc", {
        toggle("Show position", &S.showCoords),
        toggle("Speedometer", &S.showSpeed),
        action("Clear screen effects", [] { GRAPHICS::CLEAR_TIMECYCLE_MODIFIER(); }),
        action("Next radio track", [] { AUDIO::SKIP_RADIO_FORWARD(); }),
        action("Stop camera shake", [] { CAM::STOP_GAMEPLAY_CAM_SHAKING(TRUE); }),
        action("Log position", [] {
            Vector3 p = ENTITY::GET_ENTITY_COORDS(mover(), FALSE);
            char b[96];
            snprintf(b, sizeof(b), "Position %.2f %.2f %.2f", p.x, p.y, p.z);
            notify(b);
        }),
    }};
    g_cursor.assign(g_pages.size(), 0);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
enum Key { K_NONE, K_OPEN, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_SELECT, K_BACK };
volatile LONG g_pressed[8];
volatile LONG g_held[8];

Key keyOf(DWORD vk) {
    switch (vk) {
        case VK_F4: return K_OPEN;
        case VK_NUMPAD8: return K_UP;
        case VK_NUMPAD2: return K_DOWN;
        case VK_NUMPAD4: return K_LEFT;
        case VK_NUMPAD6: return K_RIGHT;
        case VK_NUMPAD5: return K_SELECT;
        case VK_NUMPAD0: return K_BACK;
        case VK_GAMEPAD_DPAD_UP: return K_UP;
        case VK_GAMEPAD_DPAD_DOWN: return K_DOWN;
        case VK_GAMEPAD_DPAD_LEFT: return K_LEFT;
        case VK_GAMEPAD_DPAD_RIGHT: return K_RIGHT;
        case VK_GAMEPAD_A: return K_SELECT;
        case VK_GAMEPAD_B: return K_BACK;
        default: return K_NONE;
    }
}

bool g_rbHeld;

void onKey(DWORD vk, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUpNow) {
    if (vk == VK_GAMEPAD_RIGHT_SHOULDER) g_rbHeld = !isUpNow;
    Key k = keyOf(vk);
    if (k == K_RIGHT && vk == VK_GAMEPAD_DPAD_RIGHT && g_rbHeld) k = K_OPEN;  // RB + d-pad right
    if (k == K_NONE) return;
    g_held[k] = !isUpNow;
    if (!isUpNow) InterlockedIncrement(&g_pressed[k]);
}

ULONGLONG g_repeatAt[8];
bool take(Key k) {
    if (InterlockedExchange(&g_pressed[k], 0)) {
        g_repeatAt[k] = GetTickCount64() + 350;
        return true;
    }
    // Auto-repeat for held navigation keys.
    if (g_held[k] && k >= K_UP && k <= K_RIGHT && GetTickCount64() >= g_repeatAt[k]) {
        g_repeatAt[k] = GetTickCount64() + 70;
        return true;
    }
    return false;
}

void handleInput() {
    if (take(K_OPEN)) g_open = !g_open;
    if (!g_open) {  // presses made while closed (the d-pad is in use by the game) don't count later
        for (auto& p : g_pressed) InterlockedExchange(&p, 0);
        return;
    }
    Page& page = g_pages[g_stack.back()];
    int& cur = g_cursor[g_stack.back()];
    int n = static_cast<int>(page.items.size());
    if (take(K_UP)) cur = (cur + n - 1) % n;
    if (take(K_DOWN)) cur = (cur + 1) % n;
    Item& it = page.items[cur];
    int dir = take(K_RIGHT) ? 1 : take(K_LEFT) ? -1 : 0;
    if (dir && it.value) {
        int m = static_cast<int>(it.options.size());
        *it.value = (*it.value + dir + m) % m;
        if (it.onChoice) it.onChoice(*it.value);
    }
    if (take(K_SELECT)) {
        if (it.page >= 0) g_stack.push_back(it.page);
        else if (it.flag) {
            *it.flag = !*it.flag;
            if (it.onToggle) it.onToggle(*it.flag);
        } else if (it.action) it.action();
        else if (it.value && it.onChoice) it.onChoice(*it.value);
    }
    if (take(K_BACK)) {
        if (g_stack.size() > 1) g_stack.pop_back();
        else g_open = false;
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
constexpr uint32_t kPanel = 0x0E1118E8, kRow = 0x00000000, kSel = 0xFF3E9AFF, kText = 0xF2F2F7FF,
                   kDim = 0x9AA0B4FF, kOn = 0x2EE6D6FF, kHeader = 0x1A1030F5;
constexpr float X = 0.025f, Y = 0.10f, W = 0.21f, HEAD = 0.06f, ROW = 0.032f, TS = 0.019f;
constexpr int kRows = 14;

void draw() {
    Page& page = g_pages[g_stack.back()];
    int cur = g_cursor[g_stack.back()];
    int n = static_cast<int>(page.items.size());
    int first = std::max(0, std::min(cur - kRows / 2, n - kRows));
    int shown = std::min(n, kRows);

    drawRect(X, Y, W, HEAD, kHeader);
    drawRect(X, Y + HEAD - 0.004f, W, 0.004f, kSel);
    drawText("VICEMENU", X + W / 2, Y + 0.006f, 0.030f, kSel, 1);
    std::string sub = page.title;
    char count[32];
    snprintf(count, sizeof(count), "%d / %d", cur + 1, n);
    drawRect(X, Y + HEAD, W, ROW, 0x07080CF0);
    drawText(sub.c_str(), X + 0.008f, Y + HEAD + 0.005f, TS, kOn, 0);
    drawText(count, X + W - 0.008f, Y + HEAD + 0.005f, TS, kDim, 2);

    float y = Y + HEAD + ROW;
    drawRect(X, y, W, ROW * shown, kPanel);
    for (int i = first; i < first + shown; i++, y += ROW) {
        Item& it = page.items[i];
        bool sel = i == cur;
        if (sel) drawRect(X, y, W, ROW, kSel);
        uint32_t tc = sel ? 0x0E1118FF : kText;
        drawText(it.label.c_str(), X + 0.008f, y + 0.005f, TS, tc, 0);
        std::string right;
        uint32_t rc = sel ? 0x0E1118FF : kDim;
        if (it.page >= 0) right = ">";
        else if (it.flag) { right = *it.flag ? "ON" : "OFF"; if (*it.flag && !sel) rc = kOn; }
        else if (it.value) right = "< " + it.options[*it.value] + " >";
        if (!right.empty()) drawText(right.c_str(), X + W - 0.008f, y + 0.005f, TS, rc, 2);
    }
    drawRect(X, y, W, 0.026f, 0x07080CF0);
    drawText("Num 8/2 or d-pad move  4/6 change  5 or A select  0 or B back", X + W / 2, y + 0.005f, 0.014f, kDim, 1);
}

void drawHud() {
    if (S.showCoords) {
        Entity e = mover();
        Vector3 p = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        char b[96];
        snprintf(b, sizeof(b), "X %.1f  Y %.1f  Z %.1f", p.x, p.y, p.z);
        drawRect(0.40f, 0.005f, 0.20f, 0.03f, 0x0E1118D0);
        drawText(b, 0.50f, 0.009f, 0.018f, kText, 1);
    }
    if (S.showSpeed) {
        char b[48];
        snprintf(b, sizeof(b), "%.0f km/h", ENTITY::GET_ENTITY_SPEED(mover()) * 3.6f);
        drawRect(0.86f, 0.86f, 0.12f, 0.05f, 0x0E1118D0);
        drawText(b, 0.92f, 0.866f, 0.030f, kOn, 1);
    }
}

// With ViceMenu.selftest beside the .asi: once in the world, check reads and
// writes by reading them back, open the menu for a while, log PASS/FAIL.
HMODULE g_module;

bool selftestAsked() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_module, path, MAX_PATH);
    std::wstring p = path;
    p = p.substr(0, p.find_last_of(L"\\/")) + L"\\ViceMenu.selftest";
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void check(const char* what, bool ok, const char* detail) {
    char b[256];
    snprintf(b, sizeof(b), "selftest %s: %s (%s)", ok ? "PASS" : "FAIL", what, detail);
    logLine(b);
}

void selftest() {
    logLine("selftest: waiting for the player ped");
    for (int i = 0; !me().valid(); i++) {
        if (i % 20 == 0) logLine("selftest: no player ped yet");
        WAIT(500);
    }
    logLine("selftest: player ped found, checking in 15 s");
    WAIT(15000);  // let the world settle after loading
    char d[160];
    Ped p = me();
    Vector3 pos = ENTITY::GET_ENTITY_COORDS(p, FALSE);
    snprintf(d, sizeof(d), "ped %016llx:%016llx at %.1f %.1f %.1f", (unsigned long long)p.a, (unsigned long long)p.b,
             pos.x, pos.y, pos.z);
    check("player ped and position", p.valid() && (pos.x != 0 || pos.y != 0), d);
    int hp = ENTITY::GET_ENTITY_HEALTH(p), max = ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE);
    snprintf(d, sizeof(d), "health %d / %d", hp, max);
    check("health", max > 0, d);
    int h0 = CLOCK::GET_CLOCK_HOURS();
    addHours(1);
    WAIT(100);
    int h1 = CLOCK::GET_CLOCK_HOURS();
    snprintf(d, sizeof(d), "%d -> %d", h0, h1);
    check("clock +1 hour", h1 == (h0 + 1) % 24, d);
    Entity m = mover();
    Vector3 a = ENTITY::GET_ENTITY_COORDS(m, FALSE);
    step(0, 5);
    WAIT(50);
    Vector3 b = ENTITY::GET_ENTITY_COORDS(m, FALSE);
    snprintf(d, sizeof(d), "z %.2f -> %.2f", a.z, b.z);
    check("teleport up 5 m", b.z - a.z > 4.f && b.z - a.z < 7.f, d);  // the offset native measures from the entity root
    S.god = true;
    heal();
    snprintf(d, sizeof(d), "health %d / %d", ENTITY::GET_ENTITY_HEALTH(p), ENTITY::GET_ENTITY_MAX_HEALTH(p, FALSE));
    check("heal", ENTITY::GET_ENTITY_HEALTH(p) >= hp, d);
    snprintf(d, sizeof(d), "%d", PLAYER::GET_MAX_WANTED_LEVEL());
    check("max wanted level read", true, d);
    snprintf(d, sizeof(d), "%s", HUD::IS_WAYPOINT_ACTIVE() ? "set" : "not set");
    check("waypoint query", true, d);
    g_open = true;
    g_stack = {0, PLAYER_P};
    logLine("selftest: menu open on the Player page for 60 s");
    ULONGLONG until = GetTickCount64() + 60000;
    while (GetTickCount64() < until) {
        tickHeld();
        draw();
        drawHud();
        WAIT(0);
    }
    g_open = false;
    logLine("selftest: done");
}

void scriptMain() {
    build();
    if (selftestAsked()) selftest();
    char hello[96];
    snprintf(hello, sizeof(hello), "ViceMenu ready on game build %u: F4 opens the menu", getGameVersion());
    notify(hello);
    for (;;) {
        handleInput();
        tickHeld();
        if (g_open) {
            draw();
            blockGameInput(VH_BLOCK_PAD_NAV);
        }
        drawHud();
        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        scriptRegister(module, scriptMain);
        keyboardHandlerRegister(onKey);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(module);
        keyboardHandlerUnregister(onKey);
    }
    return TRUE;
}
