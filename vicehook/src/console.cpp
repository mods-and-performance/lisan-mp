// The in-game native console. ` (the key left of 1) opens it; type a native's
// name and its arguments and the result shows. Every line and result also goes
// to ViceConsole.log, so trying out unnamed natives leaves a record to name
// them from. Keys don't reach the game or plugins while it is open.
//
// It runs as a ViceHook-owned script, so its native calls go through the same
// path as a plugin's.
#define VICEHOOK_BUILDING
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core.h"
#include "../sdk/inc/nativecaller.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

struct Line {
    std::string text;
    uint32_t rgba;
};
struct Result {
    std::string type;
    uint64_t cells[10];
};

constexpr uint32_t kText = 0xE8EAF2FF, kDim = 0x9AA0B4FF, kAccent = 0xFF3E9AFF, kOk = 0x2EE6D6FF, kErr = 0xFF6B6BFF;

bool g_open;
std::string g_input;
size_t g_cursor;
std::vector<Line> g_lines;
int g_scroll;  // lines scrolled up from the bottom
std::vector<std::string> g_history;
int g_histPos = -1;
std::vector<std::string> g_queue;  // entered lines, run by the console script
std::vector<Result> g_results;     // $1, $2, ...
uint64_t g_scratch[8][8];          // &0 .. &7
std::vector<const NativeInfo*> g_suggest;
int g_repeatVk;
ULONGLONG g_repeatAt;
FILE* g_log;

const char* typeName(char c) {
    switch (c) {
        case 'i': return "int";
        case 'h': return "hash";
        case 'f': return "float";
        case 'b': return "bool";
        case 'e': return "entity";
        case 'v': return "vector3";
        default: return "any";
    }
}

std::string signature(const NativeInfo* n) {
    std::string s = std::string(n->name) + "(";
    for (const char* p = n->params; *p; p++) s += std::string(p == n->params ? "" : ", ") + typeName(*p);
    s += ")";
    if (*n->ret) s += std::string(" -> ") + (*n->ret == 'c' ? std::string(n->ret + 1) + " cells" : typeName(*n->ret));
    return s + "  [" + n->confidence + "]";
}

void record(const std::string& s) {
    if (!g_log) g_log = _wfsopen((vhDir() + L"\\ViceConsole.log").c_str(), L"a", _SH_DENYNO);
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_log, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
            s.c_str());
    fflush(g_log);
}

void print(const std::string& s, uint32_t rgba = kText) {
    record(s);  // the screen and ViceConsole.log say the same
    g_lines.push_back({s, rgba});
    if (g_lines.size() > 400) g_lines.erase(g_lines.begin(), g_lines.begin() + 100);
    g_scroll = 0;
}

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return s;
}

uint32_t joaat(const std::string& s) {
    uint32_t h = 0;
    for (unsigned char c : s) {
        h += static_cast<uint8_t>(tolower(c));
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

bool parseInt(const std::string& t, uint64_t& out) {
    if (t.empty()) return false;
    const char* s = t.c_str();
    bool neg = *s == '-';
    if (neg) s++;
    char* end = nullptr;
    errno = 0;
    uint64_t v = strtoull(s, &end, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10);
    if (end == s || *end || errno) return false;
    out = neg ? static_cast<uint64_t>(-static_cast<int64_t>(v)) : v;
    return true;
}

bool parseFloat(const std::string& t, float& out) {
    if (t.empty()) return false;
    char* end = nullptr;
    out = strtof(t.c_str(), &end);
    if (end && (*end == 'f' || *end == 'F')) end++;
    return end != t.c_str() && !*end;
}

bool parseBool(const std::string& t, uint64_t& out) {
    std::string u = upper(t);
    if (u == "TRUE" || u == "ON" || u == "YES" || u == "1") return out = 1, true;
    if (u == "FALSE" || u == "OFF" || u == "NO" || u == "0") return out = 0, true;
    return false;
}

bool quoted(const std::string& t) { return t.size() >= 2 && t.front() == '"' && t.back() == '"'; }

uint64_t floatCell(float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}

// Committed, readable and not a guard page (touching another thread's stack guard would break it).
bool readable(uint64_t p) {
    if (p < 0x10000 || p > 0x7FFFFFFEFFFFull) return false;
    MEMORY_BASIC_INFORMATION mi;
    return VirtualQuery(reinterpret_cast<void*>(p), &mi, sizeof(mi)) && mi.State == MEM_COMMIT &&
           !(mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (mi.Protect & 0xEE);  // any readable protection
}

bool readMem(uint64_t p, void* out, size_t n) {
    if (!n || !readable(p) || !readable(p + n - 1)) return false;
    __try {
        memcpy(out, reinterpret_cast<const void*>(p), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A readable, NUL-terminated ASCII string at p: what an `any` cell often points to.
bool probeString(uint64_t p, char* out, size_t max) {
    if (!readable(p)) return false;
    __try {
        auto s = reinterpret_cast<const char*>(p);
        size_t i = 0;
        for (; i + 1 < max; i++) {
            char c = s[i];
            if (!c) break;
            if (c < 0x20 || c > 0x7E) return false;
            out[i] = c;
        }
        out[i] = 0;
        return i >= 2 && s[i] == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string anyCell(uint64_t v) {
    char b[160];
    if (v <= 0xFFFF) snprintf(b, sizeof(b), "%llu", static_cast<unsigned long long>(v));
    else snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    std::string s = b;
    char str[96];
    if (probeString(v, str, sizeof(str))) {
        s += " \"" + std::string(str) + "\"";
    } else if (v > 0xFFFF && v <= 0xFFFFFFFF) {
        float f;
        auto lo = static_cast<uint32_t>(v);
        memcpy(&f, &lo, 4);
        if (std::isfinite(f) && std::fabs(f) > 1e-4f && std::fabs(f) < 1e7f) {
            snprintf(b, sizeof(b), " (%gf?)", f);
            s += b;
        }
    }
    return s;
}

void addResult(const char* type, const uint64_t* cells, int n) {
    Result r{type, {}};
    memcpy(r.cells, cells, std::min(n, 10) * sizeof(uint64_t));
    g_results.push_back(r);
}

void updateSuggestions() {
    g_suggest.clear();
    size_t sp = g_input.find(' ');
    std::string word = upper(g_input.substr(0, sp));
    if (sp != std::string::npos || word.size() < 2 || word[0] == '#') return;
    size_t count;
    const NativeInfo* t = nativeTable(&count);
    for (int pass = 0; pass < 2 && g_suggest.size() < 8; pass++)
        for (size_t i = 0; i < count && g_suggest.size() < 8; i++) {
            bool pre = strncmp(t[i].name, word.c_str(), word.size()) == 0;
            if (pass == 0 ? pre : (!pre && strstr(t[i].name, word.c_str()))) g_suggest.push_back(&t[i]);
        }
}

void setInput(const std::string& s) {
    g_input = s;
    g_cursor = s.size();
    updateSuggestions();
}

void paste() {
    if (!OpenClipboard(nullptr)) return;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto w = static_cast<const wchar_t*>(GlobalLock(h))) {
            char b[1024];
            int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof(b), nullptr, nullptr);
            GlobalUnlock(h);
            std::string s(b, n > 0 ? n - 1 : 0);
            std::replace_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n' || c == '\t'; }, ' ');
            g_input.insert(g_cursor, s);
            g_cursor += s.size();
            updateSuggestions();
        }
    }
    CloseClipboard();
}

void edit(int vk) {
    bool ctrl = keyDownRaw(VK_CONTROL), alt = keyDownRaw(VK_MENU);
    switch (vk) {
        case VK_RETURN:
            if (!g_input.empty()) {
                if (g_history.empty() || g_history.back() != g_input) g_history.push_back(g_input);
                g_queue.push_back(g_input);
            }
            g_histPos = -1;
            setInput("");
            return;
        case VK_ESCAPE: g_open = false; return;
        case VK_BACK:
            if (g_cursor) g_input.erase(--g_cursor, 1);
            updateSuggestions();
            return;
        case VK_DELETE:
            if (g_cursor < g_input.size()) g_input.erase(g_cursor, 1);
            updateSuggestions();
            return;
        case VK_LEFT: if (g_cursor) g_cursor--; return;
        case VK_RIGHT: if (g_cursor < g_input.size()) g_cursor++; return;
        case VK_HOME: g_cursor = 0; return;
        case VK_END: g_cursor = g_input.size(); return;
        case VK_PRIOR: g_scroll = std::min<int>(g_scroll + 8, std::max<int>(0, static_cast<int>(g_lines.size()) - 1)); return;
        case VK_NEXT: g_scroll = std::max(0, g_scroll - 8); return;
        case VK_UP:
        case VK_DOWN: {
            if (g_history.empty()) return;
            int n = static_cast<int>(g_history.size());
            if (vk == VK_UP) g_histPos = g_histPos < 0 ? n - 1 : std::max(0, g_histPos - 1);
            else if (g_histPos >= 0) g_histPos = g_histPos + 1 >= n ? -1 : g_histPos + 1;
            setInput(g_histPos < 0 ? "" : g_history[g_histPos]);
            return;
        }
        case VK_TAB:
            if (!g_suggest.empty()) setInput(std::string(g_suggest[0]->name) + " ");
            return;
    }
    if (ctrl && !alt) {
        if (vk == 'V') paste();
        return;
    }
    BYTE state[256] = {};
    for (int k : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU})
        if (keyDownRaw(k)) state[k] = 0x80;
    wchar_t w[8];
    // Flag 4: leave the keyboard's dead-key state alone (Windows 10 1607+).
    int n = ToUnicode(vk, MapVirtualKeyW(vk, MAPVK_VK_TO_VSC), state, w, 8, 4);
    if (n <= 0) return;
    char b[32];
    int m = WideCharToMultiByte(CP_UTF8, 0, w, n, b, sizeof(b), nullptr, nullptr);
    if (m <= 0 || static_cast<unsigned char>(b[0]) < 0x20) return;
    g_input.insert(g_cursor, b, m);
    g_cursor += m;
    updateSuggestions();
}

// Held keys repeat: after 400 ms, every 35 ms.
void repeatKeys() {
    if (!g_repeatVk) return;
    if (!keyDownRaw(g_repeatVk)) { g_repeatVk = 0; return; }
    if (GetTickCount64() < g_repeatAt) return;
    g_repeatAt = GetTickCount64() + 35;
    edit(g_repeatVk);
}

// ---------------------------------------------------------------------------
// Running lines
// ---------------------------------------------------------------------------
constexpr uint64_t kPlayerPedId = 0x6471F11FF69D8A77ull;

uint64_t idOf(const char* name) {
    const NativeInfo* n = nativeByName(name);
    return n ? n->id : 0;
}

bool lookup(const std::string& word, char type, uint64_t out[2]) {
    std::string u = upper(word);
    if (u.size() > 1 && u[0] == '$') {
        uint64_t i;
        if (!parseInt(u.substr(1), i) || i < 1 || i > g_results.size()) return false;
        memcpy(out, g_results[i - 1].cells, 16);
        return true;
    }
    if (u[0] == '&' && type == 'a') {
        uint64_t i = 0;
        if (u.size() > 1 && (!parseInt(u.substr(1), i) || i > 7)) return false;
        memset(g_scratch[i], 0, sizeof(g_scratch[i]));
        out[0] = reinterpret_cast<uint64_t>(g_scratch[i]);
        return true;
    }
    Entity me = vh::invoke<Entity>(kPlayerPedId);
    if ((u == "ME" || u == "PLAYER") && type == 'e') return memcpy(out, &me, 16), true;
    if ((u == "VEH" || u == "VEHICLE") && type == 'e') {
        Entity v = vh::invoke<Entity>(idOf("GET_VEHICLE_PED_IS_USING"), me, FALSE);
        return memcpy(out, &v, 16), true;
    }
    if ((u == "HERE" || u == "POS") && type == 'v') {
        Vector3 p = vh::invoke<Vector3>(idOf("GET_ENTITY_COORDS"), me, FALSE);
        return memcpy(out, &p, 16), true;
    }
    return false;
}

// pin / unpin: keep a task object a native returned alive through the engine's own strong-handle
// helpers (docs/SPAWNING.md §2). Not natives: raw addresses in build 1.0.2.1 only.
constexpr uint32_t kPinBuild = 1794606036;
constexpr size_t kPinRva = 0x381A110, kUnpinRva = 0x205D410;  // (holder, object) / (holder)
uint64_t g_pins[8][4];   // the 32-byte holders; the first dword is the handle id, 0 when free
uint64_t g_pinned[8];    // the object each holds

DWORD engineCall(size_t rva, void* a, void* b) {
    __try {
        reinterpret_cast<void (*)(void*, void*)>(gameBase() + rva)(a, b);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}

void pin(const std::vector<std::string>& t) {
    if (getGameVersion() != kPinBuild) return print("pin only knows build 1.0.2.1", kErr);
    uint64_t obj = 0, two[2];
    if (t.size() < 2 || !(parseInt(t[1], obj) || (t[1][0] == '$' && lookup(t[1], 'a', two) && (obj = two[0], true))) ||
        !readable(obj))
        return print("pin 0x<object>|$n  (a task object a native returned)", kErr);
    int k = 0;
    while (k < 8 && static_cast<uint32_t>(g_pins[k][0])) k++;
    if (k == 8) return print("all 8 pins are in use: unpin one", kErr);
    memset(g_pins[k], 0, sizeof(g_pins[k]));
    char b[128];
    if (DWORD f = engineCall(kPinRva, g_pins[k], reinterpret_cast<void*>(obj))) {
        snprintf(b, sizeof(b), "pin faulted (0x%08X)", static_cast<unsigned>(f));
        return print(b, kErr);
    }
    g_pinned[k] = obj;
    snprintf(b, sizeof(b), "pin %d holds 0x%llX, handle 0x%08X", k, static_cast<unsigned long long>(obj),
             static_cast<uint32_t>(g_pins[k][0]));
    print(b, static_cast<uint32_t>(g_pins[k][0]) ? kOk : kErr);
}

void unpin(const std::vector<std::string>& t) {
    uint64_t k = 0;
    if (t.size() < 2) {  // list them
        int n = 0;
        for (int i = 0; i < 8; i++)
            if (static_cast<uint32_t>(g_pins[i][0])) {
                char b[96];
                snprintf(b, sizeof(b), "pin %d: 0x%llX, handle 0x%08X", i, static_cast<unsigned long long>(g_pinned[i]),
                         static_cast<uint32_t>(g_pins[i][0]));
                print(b), n++;
            }
        return print(n ? "unpin N releases one" : "nothing pinned", kDim);
    }
    if (!parseInt(t[1], k) || k > 7 || !static_cast<uint32_t>(g_pins[k][0])) return print("no pin " + t[1], kErr);
    if (DWORD f = engineCall(kUnpinRva, g_pins[k], nullptr)) {
        char b[64];
        snprintf(b, sizeof(b), "unpin faulted (0x%08X)", static_cast<unsigned>(f));
        return print(b, kErr);
    }
    g_pins[k][0] = 0;
    print("released pin " + std::to_string(k), kOk);
}

// The calling script program, as the task builder (0x192D3C0) finds it: [block + 0x1478]->vtbl[4](), through
// the game's TLS slot (spawn.cpp finds it: it differs between layers and runs).
uint64_t currentProgram() { return vhScriptProgram(); }

// tasktypes [token]: the program's type ranges (24-byte entries: +0x00 module, +0x10 first token, +0x14 end),
// or the 136-byte type record a token selects. Read-only.
void taskTypes(const std::vector<std::string>& t) {
    if (getGameVersion() != kPinBuild) return print("tasktypes only knows build 1.0.2.1", kErr);
    uint64_t prog = currentProgram();
    uint64_t tab = 0;
    uint32_t count = 0;
    char b[200];
    if (!prog || !readMem(prog + 0x148, &tab, 8) || !readMem(prog + 0x144, &count, 4))
        return print("no script program on this thread", kErr);
    snprintf(b, sizeof(b), "program 0x%llX: %u type ranges at 0x%llX", static_cast<unsigned long long>(prog), count,
             static_cast<unsigned long long>(tab));
    print(b, kOk);
    uint64_t want = 0;
    bool one = t.size() > 1 && parseInt(t[1], want);
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        struct { uint64_t mod, x; uint32_t base, end; } e;
        if (!readMem(tab + i * 24ull, &e, 24)) return print("table not readable", kErr);
        if (one && !(want >= e.base && want < e.end)) continue;
        uint64_t recs = 0;
        readMem(e.mod + 0x30, &recs, 8);
        char name[64] = "";
        uint64_t np = 0;  // a name pointer, if the module has one near its start
        for (int o = 0; o < 0x30 && !name[0]; o += 8)
            if (readMem(e.mod + o, &np, 8)) probeString(np, name, sizeof(name));
        snprintf(b, sizeof(b), "[%u] tokens %u..%u  module 0x%llX  records 0x%llX  %s", i, e.base, e.end - 1,
                 static_cast<unsigned long long>(e.mod), static_cast<unsigned long long>(recs), name);
        print(b);
        if (!one) continue;
        uint64_t rec = recs + (want - e.base) * 136;
        uint64_t q[17];
        if (!readMem(rec, q, 136)) return print("record not readable", kErr);
        int32_t six = static_cast<int32_t>(q[13] >> 32);  // dword +0x6C: negative = refused
        snprintf(b, sizeof(b), "token %llu record 0x%llX: +0x6C = %d (%s), +0x70 = 0x%08X, +0x72 = %u",
                 static_cast<unsigned long long>(want), static_cast<unsigned long long>(rec), six,
                 six < 0 ? "refused" : "accepted", static_cast<uint32_t>(q[14]), static_cast<unsigned>((q[14] >> 16) & 0xFF));
        print(b, six < 0 ? kErr : kOk);
        for (int o = 0; o < 17; o += 2) {
            char s[64] = "";
            for (int k = o; k < o + 2 && k < 17 && !s[0]; k++) probeString(q[k], s, sizeof(s));
            snprintf(b, sizeof(b), "+%03X  %016llX %016llX  %s", o * 8, static_cast<unsigned long long>(q[o]),
                     static_cast<unsigned long long>(o + 1 < 17 ? q[o + 1] : 0), s);
            print(b);
        }
        return;
    }
    if (one) print("no range holds token " + t[1] + " in this program: the builder would take its error path", kErr);
}

// spawn object|vehicle|ped KEY|$n: 3 m from you (vehicles and peds face your way). The result goes in $n like a native's.
void spawn(const std::vector<std::string>& t) {
    uint64_t key = 0, two[2];
    std::string kind = t.size() > 1 ? upper(t[1]) : "";
    if (t.size() < 3 || !(kind == "VEHICLE" || kind == "PED" || kind == "OBJECT") ||
        !(parseInt(t[2], key) || (t[2][0] == '$' && lookup(t[2], 'a', two) && (key = two[0], true))))
        return print("spawn object|vehicle|ped 0x<model key>|$n   (GET_ENTITY_MODEL veh gives a key)", kErr);
    uint64_t me[2];
    if (!lookup("me", 'e', me)) return print("no player", kErr);
    Entity ped{me[0], me[1]};
    Vector3 p = vh::invoke<Vector3>(idOf("GET_ENTITY_COORDS"), ped, FALSE);
    float h = vh::invoke<float>(idOf("GET_ENTITY_HEADING"), ped) * 3.14159265f / 180.0f;
    p.x -= 3.0f * sinf(h), p.y += 3.0f * cosf(h);  // GTA headings: 0 faces +y, counter-clockwise
    Entity e;
    float deg = h * 180.0f / 3.14159265f;
    BOOL ok = kind == "VEHICLE" ? spawnVehicle(key, p, deg, &e) : kind == "PED" ? spawnPed(key, p, deg, &e) : spawnObject(key, p, &e);
    if (!ok) return print("the game refused it (ViceHook.log says why)", kErr);
    uint64_t cells[2] = {e.a, e.b};
    addResult("e", cells, 2);
    print("$" + std::to_string(g_results.size()) + " = " + formatCells("e", cells, 2), kOk);
}

void help() {
    for (const char* s : {
             "NAME args...      call a native, e.g. SET_CLOCK_TIME 12 0 0  or  GET_ENTITY_COORDS me false",
             "   args: numbers, true/false, \"text\" (its hash), me, veh, here (your position), x y z for a",
             "   vector, $1 $2 ... (earlier results), &0 .. &7 (a zeroed buffer for natives that write through",
             "   a pointer; shown after the call)",
             "call 0xID cells...    any native id with raw cells (ints, 1.5f floats, \"text\", &0)",
             "peek ADDR|$n|&n [bytes]   memory as 64-bit words (a task object a native returned, a buffer)",
             "pin ADDR|$n           hold a task object strongly so it isn't reclaimed; unpin [N] lists/releases",
             "tasktypes [token]     this script program's task type ranges, or the record a token selects",
             "spawn object|vehicle|ped KEY  create one 3 m in front of you (KEY: a 64-bit model key or $n)",
             "find TEXT             natives whose name contains TEXT",
             "info NAME             a native's parameters, id, address and confidence",
             "trace NAME|PREFIX*|0xID   log the game's own calls to it into ViceTrace.log",
             "trace count [seconds] count calls to every native (default 10 s); trace: status; untrace: stop",
             "reload                reload the plugins (also the Insert key)",
             "# text                a note in ViceConsole.log      clear: empty this screen",
         })
        print(s, kDim);
}

void callNative(uint64_t id, const char* name, const char* params, const char* ret,
                const std::vector<std::string>& toks, size_t first) {
    if (!nativeExists(id)) return print(std::string(name) + " is not in this game build", kErr);
    std::vector<uint64_t> cells;
    std::string err;
    if (!consoleArgs(params, toks, first, lookup, cells, err)) return print(err, kErr);
    nativeInit(id);
    for (uint64_t c : cells) nativePush64(c);
    uint64_t r[16];
    memcpy(r, nativeCall(), sizeof(r));
    if (int fault = nativeLastFault()) {
        char b[96];
        snprintf(b, sizeof(b), "%s faulted (0x%08X): wrong arguments?", name, static_cast<unsigned>(fault));
        return print(b, kErr);
    }
    std::string out;
    if (*ret) {
        int n = cellsOf(ret);
        addResult(ret, r, n);
        out = "$" + std::to_string(g_results.size()) + " = " + formatCells(ret, r, n);
    } else {
        out = "done";
    }
    print(out, kOk);
    for (size_t i = first; i < toks.size(); i++) {
        if (toks[i][0] != '&') continue;
        uint64_t k = 0;
        if (toks[i].size() > 1) parseInt(toks[i].substr(1), k);
        if (k > 7) continue;
        std::string s = toks[i] + " = " + formatCells("aaaa", g_scratch[k], 4);
        print(s, kOk);
    }
}

void run(const std::string& line) {
    print("> " + line, kDim);
    if (line[0] == '#') return print("noted in ViceConsole.log", kDim);
    std::vector<std::string> t = consoleTokens(line);
    if (t.empty()) return;
    std::string cmd = upper(t[0]);
    if (cmd == "HELP" || cmd == "?") return help();
    if (cmd == "CLEAR") return g_lines.clear();
    if (cmd == "RELOAD") { requestReload(); return print("reloading the plugins", kOk); }
    if (cmd == "UNTRACE") return print(traceStop(), kOk);
    if (cmd == "TRACE") {
        if (t.size() == 1) return print(traceStatus(), kOk);
        if (upper(t[1]) == "COUNT") {
            uint64_t s = 10;
            if (t.size() > 2) parseInt(t[2], s);
            return print(traceCountStart(static_cast<int>(s)), kOk);
        }
        for (size_t i = 1; i < t.size(); i++) print(traceNatives(t[i]), kOk);
        return;
    }
    if (cmd == "FIND") {
        if (t.size() < 2) return print("find what?", kErr);
        std::string w = upper(t[1]);
        size_t count, hits = 0;
        const NativeInfo* tab = nativeTable(&count);
        for (size_t i = 0; i < count; i++)
            if (strstr(tab[i].name, w.c_str()) && hits++ < 40) print(signature(&tab[i]));
        return print(std::to_string(hits) + " found" + (hits > 40 ? " (40 shown)" : ""), kDim);
    }
    if (cmd == "INFO") {
        if (t.size() < 2) return print("info on which native?", kErr);
        const NativeInfo* n = nativeByName(upper(t[1]));
        uint64_t id = n ? n->id : 0;
        if (!n && !parseInt(t[1], id)) return print("no native " + t[1], kErr);
        if (!n) n = nativeInfo(id);
        print(n ? signature(n) : "not in the NativeDB");
        char b[160];
        auto h = static_cast<uint8_t*>(nativeHandler(id));
        if (h && !nativeHooked(id))
            snprintf(b, sizeof(b), "id 0x%016llX, handler at game+0x%llX", static_cast<unsigned long long>(id),
                     static_cast<unsigned long long>(h - gameBase()));
        else
            snprintf(b, sizeof(b), "id 0x%016llX, %s", static_cast<unsigned long long>(id),
                     h ? "ViceHook's tick hook is on it" : "not in this game build");
        return print(b, kDim);
    }
    if (cmd == "PEEK") {  // memory behind a result: task objects, out-buffers
        uint64_t addr = 0, n = 64, two[2];
        uint64_t k = 0;
        if (t.size() > 1 && t[1][0] == '&' && (t[1].size() == 1 || parseInt(t[1].substr(1), k)) && k < 8)
            addr = reinterpret_cast<uint64_t>(g_scratch[k]);  // as it is: lookup would zero it
        else if (t.size() < 2 || !(parseInt(t[1], addr) || (t[1][0] == '$' && lookup(t[1], 'a', two) && (addr = two[0], true))))
            return print("peek 0x<address>|$n|&n [bytes]", kErr);
        if (t.size() > 2) parseInt(t[2], n);
        n = std::clamp<uint64_t>(n, 8, 512) & ~7ull;
        uint8_t buf[512];
        if (!readMem(addr, buf, n)) return print("not readable", kErr);
        for (uint64_t o = 0; o < n; o += 16) {
            char b[160];
            uint64_t q[2] = {};
            memcpy(q, buf + o, std::min<uint64_t>(16, n - o));
            snprintf(b, sizeof(b), "+%03llX  %016llX %016llX", static_cast<unsigned long long>(o),
                     static_cast<unsigned long long>(q[0]), static_cast<unsigned long long>(q[1]));
            print(b);
        }
        return;
    }
    if (cmd == "TASKTYPES") return taskTypes(t);
    if (cmd == "SPAWN") return spawn(t);
    if (cmd == "PIN") return pin(t);
    if (cmd == "UNPIN") return unpin(t);
    if (cmd == "CALL") {
        uint64_t id;
        if (t.size() < 2 || !parseInt(t[1], id)) return print("call 0x<id> cells...", kErr);
        std::string params(t.size() - 2, 'a');
        char name[24];
        snprintf(name, sizeof(name), "0x%016llX", static_cast<unsigned long long>(id));
        return callNative(id, name, params.c_str(), "c4", t, 2);
    }
    const NativeInfo* n = nativeByName(cmd);
    if (!n) return print("no native or command " + t[0] + " (help lists the commands)", kErr);
    callNative(n->id, n->name, n->params, n->ret, t, 1);
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
constexpr float kH = 0.46f, kLine = 0.0215f, kTs = 0.0165f;

void draw() {
    drawRect(0, 0, 1, kH, 0x0B0E14F0);
    drawRect(0, kH, 1, 0.003f, kAccent);
    drawText("VICEHOOK CONSOLE", 0.01f, 0.008f, 0.016f, kAccent, 0);
    drawText("help lists the commands   Tab completes   Up/Down history   PgUp/PgDn scroll   ` or Esc closes",
             0.99f, 0.008f, 0.014f, kDim, 2);
    int rows = static_cast<int>((kH - 0.085f) / kLine);
    int last = static_cast<int>(g_lines.size()) - g_scroll;
    int first = std::max(0, last - rows);
    float y = 0.036f;
    for (int i = first; i < last; i++, y += kLine) drawText(g_lines[i].text.c_str(), 0.01f, y, kTs, g_lines[i].rgba, 0);

    float iy = kH - 0.036f;
    drawRect(0, iy - 0.004f, 1, 0.034f, 0x05070BFF);
    std::string shown = "> " + g_input.substr(0, g_cursor) + "|" + g_input.substr(g_cursor);
    drawText(shown.c_str(), 0.01f, iy, 0.018f, kText, 0);

    std::vector<std::string> t = consoleTokens(g_input);
    if (!t.empty())
        if (const NativeInfo* n = nativeByName(upper(t[0]))) {
            std::string s = signature(n);
            drawText(s.c_str(), 0.99f, iy - 0.026f, kTs, kOk, 2);
        }
    float sy = kH + 0.006f;
    for (auto* n : g_suggest) {
        drawRect(0, sy, 0.62f, kLine + 0.004f, 0x0B0E14F0);
        std::string s = signature(n);
        drawText(s.c_str(), 0.01f, sy + 0.002f, kTs, n == g_suggest.front() ? kText : kDim, 0);
        sy += kLine + 0.004f;
    }
}

// ViceConsole.run beside ViceHook.dll: its lines run whenever the file changes, as if typed, for
// scripted tests and experiments. "wait MS" pauses between lines. Output goes to ViceConsole.log.
FILETIME g_runStamp;
ULONGLONG g_runCheck, g_runResume;
std::vector<std::string> g_runLines;

void runFile() {
    ULONGLONG now = GetTickCount64();
    if (now >= g_runCheck) {
        g_runCheck = now + 500;
        WIN32_FILE_ATTRIBUTE_DATA a;
        std::wstring path = vhDir() + L"\\ViceConsole.run";
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) &&
            CompareFileTime(&a.ftLastWriteTime, &g_runStamp) != 0) {
            g_runStamp = a.ftLastWriteTime;
            g_runLines.clear();
            g_runResume = 0;
            if (FILE* f = _wfsopen(path.c_str(), L"r", _SH_DENYNO)) {
                char b[1024];
                while (fgets(b, sizeof(b), f)) {
                    std::string l = b;
                    while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
                    if (!l.empty()) g_runLines.push_back(l);
                }
                fclose(f);
            }
            record("ViceConsole.run changed: " + std::to_string(g_runLines.size()) + " lines");
        }
    }
    while (!g_runLines.empty() && now >= g_runResume) {
        std::string l = g_runLines.front();
        g_runLines.erase(g_runLines.begin());
        std::vector<std::string> t = consoleTokens(l);
        uint64_t ms = 0;
        if (t.size() == 2 && upper(t[0]) == "WAIT" && parseInt(t[1], ms)) {
            g_runResume = now + ms;
            record("> " + l);
            return;
        }
        run(l);
    }
}

void consoleMain() {
    print("ViceHook console: type help. Calls and results also go to ViceConsole.log.", kDim);
    for (;;) {
        runFile();
        if (g_open) {
            repeatKeys();
            while (!g_queue.empty()) {
                std::string line = g_queue.front();
                g_queue.erase(g_queue.begin());
                run(line);
            }
            draw();
            blockGameInput(VH_BLOCK_KEYBOARD);
        }
        WAIT(0);
    }
}

}  // namespace

void consoleStart() { scriptRegister(reinterpret_cast<HMODULE>(&__ImageBase), consoleMain); }
bool consoleOpen() { return g_open; }
void consoleToggle() {
    g_open = !g_open;
    g_repeatVk = 0;
}
void consolePrint(const std::string& line) {
    print(line, kOk);
}

void consoleKey(int vk) {
    bool repeats = vk != VK_RETURN && vk != VK_ESCAPE && vk != VK_TAB && vk != VK_UP && vk != VK_DOWN &&
                   !(vk >= VK_SHIFT && vk <= VK_MENU) && !(vk >= VK_LSHIFT && vk <= VK_RMENU);
    if (repeats) {
        g_repeatVk = vk;
        g_repeatAt = GetTickCount64() + 400;
    }
    edit(vk);
}

std::string formatCells(const char* types, const uint64_t* cells, int count) {
    std::string out;
    auto sep = [&] { if (!out.empty()) out += ", "; };
    int need = 0;
    if (*types != 'c')
        for (const char* p = types; *p; p++) need += *p == 'e' || *p == 'v' ? 2 : 1;
    if (*types == 'c' || need != count) {  // no types, or they don't match the cells: raw
        for (int i = 0; i < count; i++) sep(), out += anyCell(cells[i]);
        return out;
    }
    char b[96];
    int i = 0;
    for (const char* p = types; *p; p++) {
        sep();
        uint64_t c = cells[i];
        float f;
        auto lo = static_cast<uint32_t>(c);
        memcpy(&f, &lo, 4);
        switch (*p) {
            case 'i': snprintf(b, sizeof(b), "%d", static_cast<int32_t>(lo)); out += b; break;
            case 'h':  // model keys are 64-bit: show the high half when there is one
                if (c >> 32) snprintf(b, sizeof(b), "0x%016llX", static_cast<unsigned long long>(c));
                else snprintf(b, sizeof(b), "0x%08X", lo);
                out += b;
                break;
            case 'f': snprintf(b, sizeof(b), "%g", f); out += b; break;
            case 'b': out += (c & 0xFF) ? "true" : "false"; break;
            case 'e':
                if (!c && !cells[i + 1]) out += "none";
                else snprintf(b, sizeof(b), "entity %llx:%llx", static_cast<unsigned long long>(c),
                              static_cast<unsigned long long>(cells[i + 1])), out += b;
                break;
            case 'v': {
                float v[4];
                memcpy(v, cells + i, 16);
                snprintf(b, sizeof(b), "(%.2f, %.2f, %.2f)", v[0], v[1], v[2]);
                out += b;
                break;
            }
            default: out += anyCell(c);
        }
        i += *p == 'e' || *p == 'v' ? 2 : 1;
    }
    return out;
}

std::vector<std::string> consoleTokens(const std::string& line) {
    std::vector<std::string> t;
    std::string cur;
    bool inQuote = false;
    for (char c : line) {
        if (inQuote) {
            cur += c;
            if (c == '"') inQuote = false;
        } else if (c == '"') {
            cur += c;
            inQuote = true;
        } else if (c == ' ' || c == ',' || c == '(' || c == ')' || c == '\t') {
            if (!cur.empty()) t.push_back(cur), cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) t.push_back(cur);
    return t;
}

bool consoleArgs(const char* params, const std::vector<std::string>& args, size_t first,
                 const std::function<bool(const std::string&, char, uint64_t[2])>& lookup,
                 std::vector<uint64_t>& cells, std::string& error) {
    size_t a = first;
    for (const char* p = params; *p; p++) {
        if (a >= args.size()) {
            error = "missing argument " + std::to_string(p - params + 1) + " (" + typeName(*p) + "); expected " +
                    std::to_string(strlen(params)) + " arguments";
            return false;
        }
        const std::string& w = args[a];
        uint64_t two[2] = {0, 0}, v = 0;
        float f;
        bool ok = true;
        switch (*p) {
            case 'i':
            case 'h':
                if (quoted(w)) v = joaat(w.substr(1, w.size() - 2));
                else if (!parseInt(w, v) && !parseBool(w, v)) ok = lookup(w, *p, two), v = two[0];
                // A 32-bit value in its cell, as the SDK pushes it; a hash wider than that is a 64-bit model key.
                cells.push_back(*p == 'h' && (v >> 32) && w[0] != '-' ? v : static_cast<uint32_t>(v));
                break;
            case 'f':
                if (!parseFloat(w, f)) { ok = false; break; }
                cells.push_back(floatCell(f));
                break;
            case 'b':
                if (!parseBool(w, v) && !parseInt(w, v)) ok = lookup(w, *p, two), v = two[0];
                cells.push_back(v ? 1 : 0);
                break;
            case 'e': {
                std::string u = upper(w);
                size_t colon = w.find(':');
                if (u == "0" || u == "NULL" || u == "NONE") {
                } else if (colon != std::string::npos) {
                    two[0] = strtoull(w.substr(0, colon).c_str(), nullptr, 16);
                    two[1] = strtoull(w.substr(colon + 1).c_str(), nullptr, 16);
                } else {
                    ok = lookup(w, *p, two);
                }
                cells.push_back(two[0]);
                cells.push_back(two[1]);
                break;
            }
            case 'v': {
                if (lookup(w, *p, two)) {
                    cells.push_back(two[0]);
                    cells.push_back(two[1]);
                    break;
                }
                float xyz[4] = {0, 0, 0, 0};
                for (int k = 0; k < 3 && ok; k++) ok = a + k < args.size() && parseFloat(args[a + k], xyz[k]);
                if (!ok) { error = "argument " + std::to_string(p - params + 1) + " is a vector3: x y z, here or $n"; return false; }
                a += 2;
                memcpy(two, xyz, 16);
                cells.push_back(two[0]);
                cells.push_back(two[1]);
                break;
            }
            default:  // any
                if (quoted(w)) v = joaat(w.substr(1, w.size() - 2));
                else if ((w.find('.') != std::string::npos || w.back() == 'f' || w.back() == 'F') &&
                         w.find("0x") != 0 && parseFloat(w, f)) v = floatCell(f);
                else if (!parseInt(w, v) && !parseBool(w, v)) ok = lookup(w, *p, two), v = two[0];
                cells.push_back(v);
        }
        if (!ok) {
            error = "argument " + std::to_string(p - params + 1) + " (" + typeName(*p) + "): can't read " + w;
            return false;
        }
        a++;
    }
    if (a < args.size()) {
        error = "too many arguments: expected " + std::to_string(strlen(params));
        return false;
    }
    return true;
}
