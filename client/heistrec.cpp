// heistrec.asi: records how the game itself runs a store robbery, for docs/HEIST.md's hands-on version.
//
// It changes nothing in the game: it reads and writes heistrec.log beside itself (and has ViceHook's call tracer write
// the game's own calls to ViceTrace.log). Every line has the time, so both can be held side by side.
// - us: position, inside which interior, weapon, who we aim at, what tasks run, wanted level (every 200 ms, on change)
// - people within 25 m: model, group, and each change of state (intimidated, cowering, fleeing, fighting, armed, dead)
// - objects within 3 m of us indoors: which appear, go, or turn into another model (a register, its cash)
// - script threads that start and end; the vehicle and people models that show up once we are wanted (the police)
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "natives.h"

namespace {

HMODULE g_self;
FILE* g_log;
uint64_t g_t0;

uint64_t nowMs() { return GetTickCount64(); }

void logf(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

// ---- guarded reads (the layouts are vimp.cpp's: checked in game on 2026-12-10) ----------------------------
bool rd64(uintptr_t a, uint64_t& v) {
    __try { v = *reinterpret_cast<const uint64_t*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool rd32(uintptr_t a, uint32_t& v) {
    __try { v = *reinterpret_cast<const uint32_t*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool rdPos(uintptr_t e, Vector3& v) {
    __try {
        uintptr_t q = *reinterpret_cast<const uint64_t*>(e + 0x38);
        if (q < 0x10000) return false;
        const float* f = reinterpret_cast<const float*>(q + 0x90);
        v.x = f[0], v.y = f[1], v.z = f[2];
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t modelInfoOf(uint32_t index) {
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    using Fn = uint64_t (*)(uint32_t);
    __try { return reinterpret_cast<Fn>(base + 0x4E929D0)(index); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
uint64_t keyAt(uintptr_t e) {
    uint64_t dyn = 0, mi = 0, key = 0;
    uint32_t idx = 0;
    if (!rd64(e + 0x20, dyn) || !dyn || !rd32(dyn + 0x5C, idx) || !(mi = modelInfoOf(idx)) || !rd64(mi + 0x60, key)) return 0;
    return key;
}
// The entities in a pool: 2 vehicles, 3 peds, 4 objects.
std::vector<uintptr_t> pool(int type) {
    std::vector<uintptr_t> out;
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    uint64_t p = 0, entries = 0, flags = 0;
    uint32_t item = 0, used = 0, mask = 0;
    if (!base || !rd64(base + 0xABBE7C0 + 8 * type, p) || !p || !rd64(p, entries) || !rd32(p + 8, item) || !rd32(p + 0x10, used) ||
        !rd64(p + 0x28, flags) || !rd32(p + 0x30, mask) || !entries || !item || !flags || !mask)
        return out;
    for (int i = 0; i < 16384 && out.size() < used; ++i) {
        uint32_t fl = 0, et = 0;
        if (!rd32(flags + 4ull * i, fl)) break;
        if ((fl & mask) != mask) continue;
        uintptr_t e = entries + static_cast<uintptr_t>(i) * item;
        if (rd32(e + 0x30, et) && (et & 0xFF) == static_cast<uint32_t>(type)) out.push_back(e);
    }
    return out;
}

// ---- guarded natives --------------------------------------------------------------------------------------
template <typename F>
int guarded(F f, int bad = -1) {
    __try { return f(); } __except (EXCEPTION_EXECUTE_HANDLER) { return bad; }
}
int nearbyPeds(Ped me, Ped* out, int max) {
    uint64_t arr = 0;
    int n = 0;
    __try {
        vh::invoke<void>(0x8173B594DC070A03ull, me, reinterpret_cast<Any>(&arr), -1);  // GET_PED_NEARBY_PEDS
        if (arr < 0x10000) return 0;
        const uint64_t* q = reinterpret_cast<const uint64_t*>(arr);
        for (int i = 0; i + 1 < 0x800 / 8 && n < max; i++)
            if (q[i] == me.a && q[i + 1] && q[i + 1] != me.b) {
                out[n].a = q[i], out[n].b = q[i + 1];
                ++n, ++i;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return n; }
    return n;
}
bool aimTarget(int player, Entity& e) {
    __try {
        return PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(player, reinterpret_cast<Any>(&e)) && e.valid();
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t weaponOf(Ped p) {
    alignas(16) uint64_t out[4] = {};
    __try {
        WEAPON::GET_CURRENT_PED_WEAPON(p, reinterpret_cast<Any>(out), 0, TRUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return out[0];
}
uint64_t modelOf(Entity e) {
    __try { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Every task index that is on (0..599).
int taskBits(Ped p, int* out, int max) {
    int n = 0;
    __try {
        for (int i = 0; i < 600 && n < max; ++i)
            if (TASK::GET_IS_TASK_ACTIVE(p, i)) out[n++] = i;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
std::string tasksOf(Ped p) {
    int t[64];
    int n = taskBits(p, t, 64);
    std::string s;
    for (int i = 0; i < n; ++i) s += (i ? " " : "") + std::to_string(t[i]);
    return s;
}

float gap(Vector3 a, Vector3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

// ---- what is kept between looks ---------------------------------------------------------------------------
struct Person {
    int no = 0;
    uint64_t model = 0;
    std::string state, tasks;
    uint64_t seen = 0, posAt = 0, tasksAt = 0;
};
std::map<uint64_t, Person> g_people;  // by the reference's second half (the first is the same for all)
int g_count = 0;
std::set<std::pair<int, uint32_t>> g_threads;
std::map<uintptr_t, uint64_t> g_objects;
std::map<uintptr_t, Vector3> g_objectAt;
bool g_took = false;  // something went from within reach while we stood still
std::set<uint64_t> g_carsKnown, g_pedsKnown;
bool g_gateOpen = false;
uint64_t g_gateAt = 0;
int g_phase = 0;

// The game's own calls from here on, each native's first distinct ones again.
void phase(const char* why, uint64_t now) {
    if (g_gateOpen && now - g_gateAt < 4000) { logf("phase: %s (the trace goes on)", why); return; }
    g_gateOpen = true;
    g_gateAt = now;
    ++g_phase;
    logf("phase %d: %s: the game's own calls are logged from here", g_phase, why);
    vhTraceGate(TRUE);
}

Person& person(Ped p, uint64_t now) {
    Person& q = g_people[p.b];
    if (!q.no) {
        q.no = ++g_count;
        q.model = modelOf(p);
        logf("person %d: model 0x%016llX, group %08X, type-human %d, interior %d", q.no, (unsigned long long)q.model,
             (unsigned)guarded([&] { return (int)PED::GET_PED_RELATIONSHIP_GROUP_HASH(p); }, 0), guarded([&] { return (int)PED::IS_PED_HUMAN(p); }),
             guarded([&] { return INTERIOR::GET_INTERIOR_FROM_ENTITY(p); }));
    }
    q.seen = now;
    return q;
}

void scripts() {
    std::set<std::pair<int, uint32_t>> is;
    SCRIPT::SCRIPT_THREAD_ITERATOR_RESET();
    for (int k = 0; k < 512; ++k) {
        int id = SCRIPT::SCRIPT_THREAD_ITERATOR_GET_NEXT_THREAD_ID();
        if (!id) break;
        is.insert({id, static_cast<uint32_t>(SCRIPT::_GET_HASH_OF_THREAD(id))});
    }
    std::string s;
    char b[40];
    for (auto& t : is) if (!g_threads.count(t)) { snprintf(b, sizeof b, " +%08X:%d", t.second, t.first); s += b; }
    for (auto& t : g_threads) if (!is.count(t)) { snprintf(b, sizeof b, " -%08X:%d", t.second, t.first); s += b; }
    if (!s.empty()) logf("scripts (%zu):%s", is.size(), s.c_str());
    g_threads.swap(is);
}

// Objects within 3 m: a register we empty turns into another model, loses a child, or a pile of cash goes.
void objects(Vector3 at) {
    std::map<uintptr_t, uint64_t> is;
    for (uintptr_t e : pool(4)) {
        Vector3 p;
        if (!rdPos(e, p) || gap(p, at) > 3.0f) continue;
        is[e] = keyAt(e);
        auto f = g_objects.find(e);
        if (f == g_objects.end()) logf("object + 0x%016llX at %.2f %.2f %.2f (%.1f m)", (unsigned long long)is[e], p.x, p.y, p.z, gap(p, at));
        else if (f->second != is[e]) logf("object ~ 0x%016llX is now 0x%016llX", (unsigned long long)f->second, (unsigned long long)is[e]);
    }
    static Vector3 was;
    bool still = gap(was, at) < 0.3f;
    was = at;
    int taken = 0;
    for (auto& [e, k] : g_objects) {
        if (is.count(e)) continue;
        Vector3 o = g_objectAt[e];
        bool mine = still && gap(o, at) < 1.7f;
        taken += mine;
        logf("object - 0x%016llX%s from %.2f %.2f %.2f", (unsigned long long)k, mine ? " TAKEN?" : "", o.x, o.y, o.z);
    }
    g_objectAt.clear();
    for (auto& [e, k] : is) {
        Vector3 p;
        if (rdPos(e, p)) g_objectAt[e] = p;
    }
    g_objects.swap(is);
    if (taken) {
        g_took = true;
        phase("something in reach was taken", nowMs());
    }
}

// The models in the world: new ones once we are wanted are the police's (mostly).
void models(bool wanted) {
    for (int type : {2, 3}) {
        auto& known = type == 2 ? g_carsKnown : g_pedsKnown;
        for (uintptr_t e : pool(type)) {
            uint64_t k = keyAt(e);
            if (k && known.insert(k).second && wanted) logf("wanted: new %s model 0x%016llX", type == 2 ? "vehicle" : "person", (unsigned long long)k);
        }
    }
}

void look(Ped me, uint64_t now) {
    int player = PLAYER::GET_PLAYER_INDEX();
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    int inside = guarded([&] { return INTERIOR::GET_INTERIOR_AT_COORDS(at); }, 0);
    int wanted = guarded([&] { return PLAYER::GET_PLAYER_WANTED_LEVEL(me); });
    bool car = guarded([&] { return (int)PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE); }, 0) > 0;
    uint64_t gun = weaponOf(me);
    static uint64_t gunWas = 0, againAt = 0;
    if (gun != gunWas) {
        if (gunWas && inside && !car) phase("another weapon in hand", now);
        gunWas = gun;
    }
    // Between the theft and the wanted level: the calls anew every 10 s, so what reports us is in there.
    if (g_took && wanted == 0 && now - againAt > 10000) {
        againAt = now;
        phase("took something, not wanted yet", now);
    }
    static uint64_t clockAt = 0;
    if (now - clockAt > 30000) {
        clockAt = now;
        logf("game clock %02d:%02d", guarded([&] { return CLOCK::GET_CLOCK_HOURS(); }), guarded([&] { return CLOCK::GET_CLOCK_MINUTES(); }));
    }
    static int wantedWas = 0, insideWas = -1, topWanted = 0;

    Entity target;
    bool aiming = guarded([&] { return (int)PLAYER::IS_PLAYER_FREE_AIMING(player); }, 0) > 0;
    bool onPed = aimTarget(player, target) && guarded([&] { return (int)ENTITY::IS_ENTITY_A_PED(target); }, 0) > 0;
    int aimNo = onPed ? person(target, now).no : 0;

    char b[200];
    snprintf(b, sizeof b, "interior %d, weapon 0x%llX, armed %d, aiming %d at %d, wanted %d, car %d, shooting %d", inside, (unsigned long long)weaponOf(me),
             guarded([&] { return (int)WEAPON::IS_PED_ARMED(me, 7); }), aiming, aimNo, wanted,
             guarded([&] { return (int)PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE); }), guarded([&] { return (int)PED::IS_PED_SHOOTING(me); }));
    static std::string was;
    static uint64_t saidAt = 0;
    if (b != was || now - saidAt > 2000) {
        was = b;
        saidAt = now;
        logf("me: %.2f %.2f %.2f heading %.2f | %s", at.x, at.y, at.z, ENTITY::GET_ENTITY_HEADING(me), b);
    }
    static std::string myTasks;
    std::string t = tasksOf(me);
    if (t != myTasks) { myTasks = t; logf("my tasks: %s", t.c_str()); }

    if (inside != insideWas) {
        insideWas = inside;
        logf("we are %s", inside ? "in a building" : "outside");
        if (g_phase || (inside && !car)) phase(inside ? "went in" : "went out", now);
    }
    if (onPed && inside && !g_phase) phase("aiming at someone indoors", now);
    if (wanted != wantedWas) {
        logf("wanted level %d -> %d", wantedWas, wanted);
        models(wantedWas > 0);  // what was there before the police
        if (wanted >= 0) phase(wanted > wantedWas ? "wanted level up" : "wanted level down", now);
        if (wanted == 0 && topWanted > 0) {
            g_took = false;
            topWanted = 0;
            showNotification("Recorder: you got away. It is all saved. Close the game when you are ready.");
        }
        topWanted = std::max(topWanted, wanted);
        wantedWas = wanted;
    }

    Ped around[64];
    int n = nearbyPeds(me, around, 64), busy = 0;
    for (int i = 0; i < n; ++i) {
        Ped p = around[i];
        if (!guarded([&] { return (int)ENTITY::DOES_ENTITY_EXIST(p); }, 0)) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        float d = gap(c, at);
        if (d > 25.0f) continue;
        Person& q = person(p, now);
        int scared = guarded([&] { return (int)PED::_IS_PED_INTIMIDATED(p); });
        snprintf(b, sizeof b, "intimidated %d, cowering %d, fleeing %d, fights us %d, armed %d, dead %d, weapon 0x%llX", scared,
                 guarded([&] { return PED::_IS_PED_COWERING(p); }), guarded([&] { return (int)PED::IS_PED_FLEEING(p); }),
                 guarded([&] { return (int)PED::IS_PED_IN_COMBAT(p, me); }), guarded([&] { return (int)WEAPON::IS_PED_ARMED(p, 7); }),
                 guarded([&] { return (int)ENTITY::IS_ENTITY_DEAD(p); }), (unsigned long long)weaponOf(p));
        bool changed = q.state != b;
        if (changed || now - q.posAt > 3000) {
            q.state = b;
            q.posAt = now;
            logf("person %d: %.1f m, at %.2f %.2f %.2f, interior %d | %s", q.no, d, c.x, c.y, c.z, guarded([&] { return INTERIOR::GET_INTERIOR_FROM_ENTITY(p); }), b);
        }
        if (scared > 0 && !g_phase) phase("someone is intimidated", now);
        // What they are doing, for the ones that matter: near us, up to six a look.
        if ((d < 12.0f || q.no == aimNo) && busy < 6 && now - q.tasksAt > 400) {
            ++busy;
            q.tasksAt = now;
            std::string ts = tasksOf(p);
            if (ts != q.tasks) { q.tasks = ts; logf("person %d tasks: %s", q.no, ts.c_str()); }
        }
    }
    for (auto it = g_people.begin(); it != g_people.end();) it = now - it->second.seen > 60000 ? g_people.erase(it) : std::next(it);

    if (inside) objects(at);
    else if (!g_objects.empty()) g_objects.clear();
    static uint64_t modelsAt = 0;
    if (now - modelsAt > 3000) { modelsAt = now; models(wanted > 0); }
}

void traceOn() {
    // Hooked now, while the game loads, with the log closed: opening it later stops no thread.
    vhTraceGate(FALSE);
    for (const char* p : {"TASK_*", "_TASK_*", "~WANTED", "~MONEY", "~INTIMID", "~LOOT", "~CRIME", "~POLICE", "~WITNESS", "~PICKUP", "~ANIM_SCENE", "~INVENTORY", "~ITEM",
                          "~DISPATCH", "~SPEECH", "~PROMPT", "~INTERACT", "~THREAT", "~_LAW_", "CREATE_*", "~SPAWN", "~REQUEST_MODEL", "~MODEL_LOADED", "~CLOCK", "~SCENARIO", "~REPORT"})
        vhTrace(p);
    logf("the trace is ready (closed)");
}

void scriptMain() {
    char path[MAX_PATH];
    GetModuleFileNameA(g_self, path, sizeof path);
    std::string dir(path);
    dir.resize(dir.find_last_of("\\/") + 1);
    g_log = _fsopen((dir + "heistrec.log").c_str(), "w", _SH_DENYNO);
    logf("heistrec: built %s %s", __DATE__, __TIME__);
    if (GetFileAttributesA((dir + "notrace").c_str()) != INVALID_FILE_ATTRIBUTES) logf("no trace (a notrace file is here)");
    else traceOn();
    uint64_t next = 0, nextScripts = 0, up = 0;
    while (true) {
        uint64_t now = nowMs();
        Ped me = PLAYER::PLAYER_PED_ID();
        if (me.valid() && guarded([&] { return (int)ENTITY::DOES_ENTITY_EXIST(me); }, 0) > 0) {
            if (!up) { up = now; logf("the world is up"); }
            if (now - up > 5000) {
                static bool told = false;
                if (!told) { told = true; showNotification("Recorder on. Rob a store the way you normally do, then get away."); }
                if (now >= next) { next = now + 200; look(me, now); }
                if (now >= nextScripts) { nextScripts = now + 500; scripts(); }
            }
        }
        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        scriptRegister(module, scriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        scriptUnregister(module);
        if (g_log) fclose(g_log);
    }
    return TRUE;
}
