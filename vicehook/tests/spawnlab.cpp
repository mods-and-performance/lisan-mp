// SpawnLab.asi: a dev plugin for the spawning experiments in docs/SPAWNING.md, run in game and hot reloaded
// (Insert, or "reload" in ViceConsole.run). Not shipped. Writes SpawnLab.log beside itself.
// Build 1.0.2.1 only: it reads engine structures at fixed offsets.
#include <windows.h>
#include <intrin.h>

#include <cstdint>
#include <cstdio>
#include <share.h>

#include "../sdk/inc/main.h"
#include "../sdk/inc/natives.h"

static HMODULE g_self;
static FILE* g_log;

static void say(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

static bool readable(uint64_t p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    for (uint64_t q = p & ~0xFFFull; q < p + n; q += 0x1000)
        if (p < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT ||
            (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & 0xEE))
            return false;
    return true;
}

static bool rd(uint64_t p, void* out, size_t n) {
    if (!readable(p, n)) return false;
    __try {
        memcpy(out, reinterpret_cast<void*>(p), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static const char* str(uint64_t p) {  // a short printable string at p, or ""
    static char b[64];
    b[0] = 0;
    if (!rd(p, b, 48)) return "";
    b[48] = 0;
    for (int i = 0; b[i]; i++)
        if (b[i] < 0x20 || b[i] > 0x7E) return (i >= 3 ? (b[i] = 0, b) : (b[0] = 0, b));
    return strlen(b) >= 3 ? b : "";
}

// The calling script program, as the task builder (0x192D3C0) finds it.
static uint64_t currentProgram() {
    __try {
        // VIctory moves the game's TLS slots 16 entries up: its thunk for the game's gs:[0x58] adds 0x80.
        auto block = *reinterpret_cast<uint8_t**>(__readgsqword(0x58) + 0x80);
        auto ctx = *reinterpret_cast<uint8_t**>(block + 0x1478);
        if (!ctx) return 0;
        auto fn = (*reinterpret_cast<uint64_t* (***)(void*)>(ctx))[4];
        return reinterpret_cast<uint64_t>(fn(ctx));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

struct Range {
    uint64_t mod, x;
    uint32_t base, end;
};

static void dumpTypes(const uint32_t* tokens, int nt) {
    uint64_t prog = currentProgram(), tab = 0;
    uint32_t count = 0;
    if (!prog || !rd(prog + 0x148, &tab, 8) || !rd(prog + 0x144, &count, 4)) return say("no program on this thread");
    say("program 0x%llX: %u type ranges at 0x%llX", prog, count, tab);
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        Range e;
        if (!rd(tab + i * 24ull, &e, 24)) return say("table not readable at %u", i);
        uint64_t recs = 0, w[6] = {};
        rd(e.mod + 0x30, &recs, 8);
        rd(e.mod, w, sizeof(w));
        const char* name = "";
        for (int k = 0; k < 6 && !*name; k++) name = str(w[k]);
        say("[%u] tokens %u..%u module 0x%llX records 0x%llX x=0x%llX %s", i, e.base, e.end - 1, e.mod, recs, e.x, name);
    }
    for (int j = 0; j < nt; j++) {
        uint32_t want = tokens[j];
        bool found = false;
        for (uint32_t i = 0; i < count && i < 4096 && !found; i++) {
            Range e;
            if (!rd(tab + i * 24ull, &e, 24) || want < e.base || want >= e.end) continue;
            found = true;
            uint64_t recs = 0, q[17];
            rd(e.mod + 0x30, &recs, 8);
            uint64_t rec = recs + (want - e.base) * 136ull;
            if (!rd(rec, q, 136)) {
                say("token %u: range [%u], record 0x%llX not readable", want, i, rec);
                continue;
            }
            say("token %u: range [%u], record 0x%llX, +0x6C = %d", want, i, rec, static_cast<int32_t>(q[13] >> 32));
            for (int o = 0; o < 17; o += 2) {
                const char* s1 = str(q[o]);
                say("  +%03X %016llX %016llX  %s", o * 8, q[o], o + 1 < 17 ? q[o + 1] : 0ull, *s1 ? s1 : str(o + 1 < 17 ? q[o + 1] : 0));
            }
        }
        if (!found) say("token %u: in no range of this program", want);
    }
}

static DWORD engineCall(size_t rva, void* a, void* b) {
    __try {
        reinterpret_cast<void (*)(void*, void*)>(static_cast<uint8_t*>(getGameBase()) + rva)(a, b);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}

// The calling program's token for a type, found by the type's hash (record +0x10). Tokens are per program:
// each program lists its modules in its own order, so a type's token is that module's base plus its index.
static uint32_t tokenForType(uint64_t typeHash) {
    uint64_t prog = currentProgram(), tab = 0;
    uint32_t count = 0;
    if (!prog || !rd(prog + 0x148, &tab, 8) || !rd(prog + 0x144, &count, 4)) return 0;
    static uint8_t buf[136 * 4096];
    for (uint32_t i = 0; i < count && i < 64; i++) {
        Range e;
        uint64_t recs = 0;
        if (!rd(tab + i * 24ull, &e, 24) || !rd(e.mod + 0x30, &recs, 8)) continue;
        for (uint32_t first = e.base; first < e.end; first += 4096) {
            uint32_t n = e.end - first < 4096 ? e.end - first : 4096;
            if (!rd(recs + (first - e.base) * 136ull, buf, n * 136ull)) break;
            for (uint32_t k = 0; k < n; k++)
                if (*reinterpret_cast<uint64_t*>(buf + k * 136 + 0x10) == typeHash) return first + k;
        }
    }
    return 0;
}

// Where a strong handle (table 2, from 0x381A110) points now: the GC moves objects and updates the slot.
// Slots: heap context (game TLS block +0x1470) -> [+0x1610] + slot * [+0x161C], each `object | 1 << 56`.
static uint64_t resolveStrong(uint32_t handle) {
    __try {
        auto block = *reinterpret_cast<uint8_t**>(__readgsqword(0x58) + 0x80);
        auto ctx = *reinterpret_cast<uint8_t**>(block + 0x1470);
        uint64_t slots = *reinterpret_cast<uint64_t*>(ctx + 0x1610);
        uint32_t stride = *reinterpret_cast<uint32_t*>(ctx + 0x161C);
        uint64_t v = 0;
        if (!rd(slots + ((handle >> 4) & 0xFFFFFF) * static_cast<uint64_t>(stride), &v, 8)) return 0;
        return v & 0x00FFFFFFFFFFFFFFull;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Runs only when SpawnLab.go exists beside the plugin ("TYPEHASH MODELKEY", hex); renamed to .done after.
// Replays a game create call with a captured token, pins the task, and logs it frame by frame.
static void createExperiment(const wchar_t* dir) {
    wchar_t go[MAX_PATH], done[MAX_PATH];
    swprintf_s(go, L"%sSpawnLab.go", dir);
    swprintf_s(done, L"%sSpawnLab.done", dir);
    FILE* f = _wfsopen(go, L"r", _SH_DENYNO);
    if (!f) return say("no SpawnLab.go: create experiment skipped");
    // "TYPEHASH MODELKEY" for an object; "TYPEHASH MODELKEY CELL1" for a vehicle (all hex). CELL1 is the
    // block's +0x08, which the game passes per model (copied from a traced call).
    unsigned long long typeHash = 0, model = 0, cell1 = 0;
    int got = fscanf_s(f, "%llx %llx %llx", &typeHash, &model, &cell1);
    fclose(f);
    DeleteFileW(done);
    MoveFileW(go, done);
    if (got < 2) return say("SpawnLab.go: expected \"TYPEHASH MODELKEY\" in hex");
    unsigned token = tokenForType(typeHash);
    if (!token) return say("type 0x%016llX is in none of this program's modules: nothing created", typeHash);
    // Model natives take the full 64-bit key (natives.h types it as a 32-bit Hash).
    auto modelCall = [&](uint64_t id, bool flag) {
        nativeInit(id);
        nativePush64(model);
        if (flag) nativePush64(0);
        return static_cast<int>(nativeCall()[0]);
    };
    say("model valid %d, loaded %d", modelCall(0xF848F103C6D37271ull, false), modelCall(0x622A2E49ED7C4747ull, false));
    modelCall(0x9DB903CF05D701C5ull, true);  // REQUEST_MODEL
    int waited = 0;
    while (!modelCall(0x622A2E49ED7C4747ull, false) && waited < 5000) scriptWait(50), waited += 50;
    say("after REQUEST_MODEL: loaded %d (%d ms)", modelCall(0x622A2E49ED7C4747ull, false), waited);
    Ped me = PLAYER::PLAYER_PED_ID();
    Vector3 p = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    bool vehicle = got == 3;
    p.x += vehicle ? 5.0f : 2.0f;
    say("create %s: token %u model 0x%016llX at (%.2f, %.2f, %.2f)", typeHash == 0x50C400F33D4A0D55ull ? "ped" : vehicle ? "vehicle" : "object", token, model, p.x, p.y, p.z);
    Any task;
    if (typeHash == 0x50C400F33D4A0D55ull) {
        // A ped, as the game's calls pass it (trace 2026-12-01): model, position, heading, true, false, true,
        // (unread), a per-call u64 (0 here), -15793149, true, two cells {0, managed object} (0, 0 here), token.
        uint64_t cells[14] = {model, 0, 0, 0, 1, 0, 1, 0, 0, static_cast<uint32_t>(-15793149), 1, 0, 0, token};
        memcpy(&cells[1], &p, 16);
        nativeInit(0x84FAC91ED5FE7B56ull);
        for (uint64_t c : cells) nativePush64(c);
        task = nativeCall()[0];
    } else if (vehicle) {
        // The 96-byte block as the game's own calls fill it: model, +0x08, -1 at +0x1C, position at +0x20,
        // heading at +0x30, flags 0x10100 at +0x38, -1.0f at +0x54; then the cancel token (0) and the type token.
        uint64_t cells[14] = {model, cell1, 0, 0xFFFFFFFF00000000ull};
        memcpy(&cells[4], &p.x, 4), memcpy(reinterpret_cast<uint8_t*>(&cells[4]) + 4, &p.y, 4), memcpy(&cells[5], &p.z, 4);
        cells[7] = 0x10100, cells[10] = 0xBF80000000000000ull, cells[13] = token;
        nativeInit(0xE964952958DEF7B3ull);
        for (uint64_t c : cells) nativePush64(c);
        task = nativeCall()[0];
    } else {
        // as the game's calls pass it: false, true, (unread), false, false, 0, cancel token (0 here), token
        task = OBJECT::VI_CREATE_OBJECT_ASYNC(model, p, FALSE, TRUE, 0, FALSE, FALSE, 0, 0, static_cast<int>(token));
    }
    say("task 0x%llX", task);
    uint64_t q[8];
    if (!rd(task, q, 64)) return say("task not readable: stopping");
    uint64_t holder[4] = {};
    DWORD fault = engineCall(0x381A110, holder, reinterpret_cast<void*>(task));
    say("pin: fault 0x%08X, handle 0x%08X", fault, static_cast<uint32_t>(holder[0]));
    uint64_t last[8] = {};
    for (int frame = 0; frame < 300; frame++) {
        uint64_t now = resolveStrong(static_cast<uint32_t>(holder[0]));
        if (now != task) say("frame %d: the task is now at 0x%llX", frame, now), task = now;
        if (!rd(task, q, 64)) {
            say("frame %d: task not readable", frame);
            break;
        }
        if (memcmp(q, last, 64)) {
            say("frame %d: %016llX %016llX %016llX %016llX | %016llX %016llX %016llX %016llX", frame, q[0], q[1], q[2], q[3],
                q[4], q[5], q[6], q[7]);
            memcpy(last, q, 64);
        }
        if (((q[2] >> 16) & 0xFF) == 5 && q[5]) break;  // status byte +0x12 = 5 (done), +0x28 filled
        scriptWait(0);
    }
    Entity e;
    memcpy(&e, &q[5], sizeof(e));
    say("entity at +0x28: %016llX %016llX, exists %d", q[5], q[6], ENTITY::DOES_ENTITY_EXIST(e));
    if (ENTITY::DOES_ENTITY_EXIST(e)) {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        say("entity coords (%.2f, %.2f, %.2f)", c.x, c.y, c.z);
    }
    uint64_t wide[16];  // does the result copy run past the task's 0x40 bytes?
    if (rd(task, wide, 128))
        for (int i = 0; i < 16; i += 4) say("  +%02X %016llX %016llX %016llX %016llX", i * 8, wide[i], wide[i + 1], wide[i + 2], wide[i + 3]);
    // The pin is kept unless SpawnLab.release exists: whether a release after status 5 is safe is being tested.
    wchar_t rel[MAX_PATH];
    swprintf_s(rel, L"%sSpawnLab.release", dir);
    if (GetFileAttributesW(rel) != INVALID_FILE_ATTRIBUTES && ((q[2] >> 16) & 0xFF) == 5) {
        // SpawnLab.release beside the plugin: release the pin once the task is done (status 5)
        say("released after status 5: fault 0x%08X", engineCall(0x205D410, holder, nullptr));
        return;
    }
    say("pin kept (handle 0x%08X)", static_cast<uint32_t>(holder[0]));
}

// A managed object: its words, the hash of its type record (+0x00 -> record +0x10), and strings it points to.
static void dumpObject(const char* label, uint64_t obj, int depth) {
    uint64_t w[16], rec[3];
    if (!rd(obj, w, 128)) return say("%s 0x%llX: not readable", label, obj);
    uint64_t typeHash = rd(w[0], rec, 24) ? rec[2] : 0;
    say("%s 0x%llX: type record 0x%llX, type hash 0x%016llX", label, obj, w[0], typeHash);
    uint64_t names[2];
    if (rd(w[0] + 0x58, names, 16))
        for (uint64_t np : names) {
            uint8_t b[40];
            if (!rd(np, b, 40)) continue;
            char hex[130] = "", txt[41] = "";
            for (int k = 0; k < 40; k++) sprintf_s(hex + k * 3, 4, "%02X ", b[k]), txt[k] = b[k] >= 0x20 && b[k] < 0x7F ? b[k] : '.';
            say("  name? 0x%llX: %s |%s|", np, hex, txt);
        }
    for (int i = 0; i < 16; i++) {
        const char* sv = str(w[i]);
        char wide[80] = "";  // UTF-16 text (managed strings)
        uint16_t u[40];
        if (!*sv && rd(w[i], u, 80)) {
            for (int k = 0; k < 40; k++) {  // skip a short header, take the first run of printable chars
                int j = 0;
                while (k + j < 40 && u[k + j] >= 0x20 && u[k + j] < 0x7F) wide[j] = static_cast<char>(u[k + j]), j++;
                if (j >= 4) { wide[j] = 0; break; }
                wide[0] = 0;
            }
        }
        say("  +%02X %016llX %s%s", i * 8, w[i], sv, wide);
    }
    if (depth > 0)
        for (int i = 1; i < 16; i++)
            if (w[i] >= 0x500000000ull && w[i] < 0x1000000000ull && (w[i] & 7) == 0) {
                char l[32];
                sprintf_s(l, "%s+%02X", label, i * 8);
                dumpObject(l, w[i], depth - 1);
            }
}

// SpawnLab.inspect ("HANDLE" hex): dumps a still-pinned task and what its result points to.
static void inspect(const wchar_t* dir) {
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%sSpawnLab.inspect", dir);
    FILE* f = _wfsopen(path, L"r", _SH_DENYNO);
    if (!f) return;
    unsigned handle = 0;
    fscanf_s(f, "%x", &handle);
    fclose(f);
    DeleteFileW(path);
    uint64_t task = resolveStrong(handle);
    say("inspect handle 0x%08X -> 0x%llX", handle, task);
    if (task) dumpObject("task", task, 2);
}

// SpawnLab.types: dumps the records of the hashes listed in it (hex, one per line), then lists every record in this
// program that shares the first one's words at +0x18 (low dword masked), +0x20 and +0x28: candidate sibling types.
static void typeSurvey(const wchar_t* dir) {
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%sSpawnLab.types", dir);
    FILE* f = _wfsopen(path, L"r", _SH_DENYNO);
    if (!f) return;
    unsigned long long hashes[8];
    int n = 0;
    while (n < 8 && fscanf_s(f, "%llx", &hashes[n]) == 1) n++;
    fclose(f);
    DeleteFileW(path);
    uint64_t prog = currentProgram(), tab = 0;
    uint32_t count = 0;
    if (!prog || !rd(prog + 0x148, &tab, 8) || !rd(prog + 0x144, &count, 4)) return say("types: no program");
    static uint8_t buf[136 * 4096];
    uint64_t ref[17] = {};
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t i = 0; i < count && i < 64; i++) {
            Range e;
            uint64_t recs = 0;
            if (!rd(tab + i * 24ull, &e, 24) || !rd(e.mod + 0x30, &recs, 8)) continue;
            for (uint32_t first = e.base; first < e.end; first += 4096) {
                uint32_t m = e.end - first < 4096 ? e.end - first : 4096;
                if (!rd(recs + (first - e.base) * 136ull, buf, m * 136ull)) break;
                for (uint32_t k = 0; k < m; k++) {
                    auto r = reinterpret_cast<uint64_t*>(buf + k * 136);
                    if (pass == 0) {
                        for (int h = 0; h < n; h++)
                            if (r[2] == hashes[h]) {
                                say("type 0x%016llX: token %u (range [%u], module 0x%llX)", hashes[h], first + k, i, e.mod);
                                for (int o = 0; o < 17; o += 4)
                                    say("  +%02X %016llX %016llX %016llX %016llX", o * 8, r[o], o + 1 < 17 ? r[o + 1] : 0,
                                        o + 2 < 17 ? r[o + 2] : 0, o + 3 < 17 ? r[o + 3] : 0);
                                if (h == 0) memcpy(ref, r, 136);
                            }
                    } else if (ref[2] && (r[6] >> 32) == (ref[6] >> 32) && r[4] == ref[4]) {  // same open generic, same kind
                        say("sibling: token %u hash 0x%016llX  +08 %016llX +18 %016llX +68 %016llX +70 %016llX", first + k,
                            r[2], r[1], r[3], r[13], r[14]);
                    }
                }
            }
        }
}

static wchar_t g_dir[MAX_PATH];

static void labMain() {
    if (getGameVersion() != 1794606036) return say("unknown build %u: nothing done", getGameVersion());
    {  // how the game's code reaches its TLS here (VIctory loads it, so it may not be TLS index 0)
        auto base = static_cast<uint8_t*>(getGameBase());
        uint8_t code[48];
        rd(reinterpret_cast<uint64_t>(base) + 0x192D3D0, code, 48);
        char hex[160] = "";
        for (int i = 0; i < 48; i++) sprintf_s(hex + i * 3, 4, "%02X ", code[i]);
        say("code at 0x192D3D0: %s", hex);
        uint32_t idx = 0xFFFFFFFF;
        rd(reinterpret_cast<uint64_t>(base) + 0x192D3D9 + 0x54db753, &idx, 4);
        uint64_t arr = __readgsqword(0x58) + 0x80;
        say("game _tls_index %u, gs:[0x58] 0x%llX", idx, arr);
        int32_t rel = 0;
        memcpy(&rel, code + 10, 4);
        uint64_t thunk = reinterpret_cast<uint64_t>(base) + 0x192D3D9 + 5 + rel;
        uint8_t tc[96];
        if (rd(thunk, tc, 96)) {
            char th[300] = "";
            for (int i = 0; i < 96; i++) sprintf_s(th + i * 3, 4, "%02X ", tc[i]);
            say("thunk at game%+lld: %s", static_cast<long long>(thunk - reinterpret_cast<uint64_t>(base)), th);
        }
        for (uint32_t i = 0; i < 8; i++) {
            uint64_t blk = 0, ctx = 0, c2 = 0;
            rd(arr + i * 8, &blk, 8);
            rd(blk + 0x1478, &ctx, 8);
            rd(blk + 0x1470, &c2, 8);
            say("  slot %u: block 0x%llX  +0x1470 0x%llX  +0x1478 0x%llX", i, blk, c2, ctx);
        }
    }
    // Tokens the game's own create calls passed (ViceTrace.log, 2026-12-01): vehicle 2810 (threads 32, 33),
    // object 35599 (thread 29) and 1443 (thread 32), world item 36620 (thread 7, ViceHook's own thread).
    const uint32_t tokens[] = {2810, 35599, 1443, 36620};
    dumpTypes(tokens, 4);
    inspect(g_dir);
    typeSurvey(g_dir);
    createExperiment(g_dir);
    say("done");
    for (;;) scriptWait(1000);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        wchar_t p[MAX_PATH];
        DWORD n = GetModuleFileNameW(module, p, MAX_PATH);  // the mods folder (ViceHook maps the shadow copy back)
        while (n && p[n - 1] != L'\\') n--;
        wcsncpy_s(g_dir, p, n);
        wcscpy_s(p + n, MAX_PATH - n, L"SpawnLab.log");
        g_log = _wfsopen(p, L"w", _SH_DENYNO);
        if (g_log) scriptRegister(module, labMain);
    } else if (reason == DLL_PROCESS_DETACH && g_log) {
        fclose(g_log);
    }
    return TRUE;
}
