// The native call tracer: logs the game's own calls to chosen natives (their
// arguments, results and the calling script thread) to ViceTrace.log, or counts
// every native's calls for a few seconds. Calls made by ViceHook and plugins
// are left out (t_ours).
//
// Each traced handler is detoured to a small thunk that loads the native's slot
// into rdx and jumps to traceEntry(ctx, slot); handlers take only rcx. Hooks are
// disabled when tracing stops, never removed, and slots and thunks are never
// freed: a game thread may still be inside one.
#define VICEHOOK_BUILDING
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "MinHook.h"
#include "core.h"
#include "../sdk/inc/main.h"

namespace {

struct Slot {
    uint64_t id;
    const NativeInfo* info;  // null when the id is not in the NativeDB
    Handler orig = nullptr;
    void* target = nullptr;
    bool on = false;
    std::atomic<int64_t> calls{0};
    std::atomic<int> logged{0};
    std::mutex seenLock;
    std::unordered_set<uint64_t> seen;
};

constexpr int kMaxLines = 40;         // distinct calls logged per native per trace
constexpr size_t kMaxTraced = 1000;   // natives at once with arguments logged
constexpr size_t kThunkBytes = 32, kThunkArea = 1 << 18;
constexpr uint64_t kThisThread = 0x9410969FAAADA3CBull;  // GET_ID_OF_THIS_THREAD

std::unordered_map<uint64_t, Slot*> g_slots;  // script thread only
uint8_t* g_thunks;
size_t g_thunkUsed;
std::atomic<bool> g_countOnly{false};
std::atomic<bool> g_gate{true};  // false: the hooks stay, nothing is logged (traceGate)
ULONGLONG g_countStart, g_countEnd;
std::mutex g_fileLock;
FILE* g_file;

void writeLine(const std::string& s) {
    std::lock_guard<std::mutex> lock(g_fileLock);
    if (!g_file) {
        g_file = _wfsopen((vhDir() + L"\\ViceTrace.log").c_str(), L"a", _SH_DENYNO);
        if (!g_file) return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_file, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, s.c_str());
    fflush(g_file);
}

int64_t thisThread() {
    auto h = reinterpret_cast<Handler>(nativeHandler(kThisThread));
    if (!h) return -1;
    uint64_t ret[4] = {};
    NativeContext c{nullptr, ret, 0, 1};
    bool was = t_ours;
    t_ours = true;  // in case GET_ID_OF_THIS_THREAD is traced too
    h(&c);
    t_ours = was;
    return static_cast<int32_t>(ret[0]);
}

const char* nameOf(const Slot* s, char* buf) {
    if (s->info) return s->info->name;
    snprintf(buf, 24, "_0x%016llX", static_cast<unsigned long long>(s->id));
    return buf;
}

uint64_t taskTypeHash(uint64_t task);

void logCall(Slot* s, const uint64_t* args, int n, const uint64_t* ret) {
    int rc = s->info ? cellsOf(s->info->ret) : 1;
    uint64_t h = 1469598103934665603ull;  // FNV-1a over the argument and result cells
    auto mix = [&](uint64_t v) { for (int i = 0; i < 8; i++, v >>= 8) h = (h ^ (v & 0xFF)) * 1099511628211ull; };
    for (int i = 0; i < n; i++) mix(args[i]);
    for (int i = 0; i < rc; i++) mix(ret[i]);
    {
        std::lock_guard<std::mutex> lock(s->seenLock);
        if (!s->seen.insert(h).second) return;
    }
    if (s->logged.fetch_add(1) >= kMaxLines) return;
    char name[24];
    std::string line = "thread " + std::to_string(thisThread()) + "  " + nameOf(s, name) + "(" +
                       formatCells(s->info ? s->info->params : "", args, n) + ")";
    if (rc) line += " -> " + formatCells(s->info ? s->info->ret : "a", ret, rc);
    if (rc && strstr(nameOf(s, name), "_ASYNC")) {  // the task's type, to find the same type's token from another program
        uint64_t hash = taskTypeHash(ret[0]);
        char b[48];
        snprintf(b, sizeof(b), "  task type 0x%016llX", static_cast<unsigned long long>(hash));
        if (hash) line += b;
    }
    if (s->logged.load() == kMaxLines) line += "  [no more distinct calls logged for this native]";
    writeLine(line);
}

// A task object's type hash: its +0x00 is the type record, whose +0x10 is the hash. 0 when not readable.
uint64_t taskTypeHash(uint64_t task) {
    if (task < 0x10000 || task > 0x7FFFFFFEFFFFull) return 0;
    __try {
        uint64_t rec = *reinterpret_cast<uint64_t*>(task);
        if (rec < 0x10000 || rec > 0x7FFFFFFEFFFFull) return 0;
        return *reinterpret_cast<uint64_t*>(rec + 0x10);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void traceEntry(NativeContext* ctx, Slot* s) {
    if (ctx->argc < 0 || t_ours) return s->orig(ctx);
    if (g_countOnly.load(std::memory_order_relaxed)) {
        s->orig(ctx);
        s->calls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (!g_gate.load(std::memory_order_relaxed)) return s->orig(ctx);
    uint64_t args[32];
    int n = std::min<int>(ctx->argc, 32);
    if (n > 0) memcpy(args, ctx->args, n * sizeof(uint64_t));
    s->orig(ctx);
    s->calls.fetch_add(1, std::memory_order_relaxed);
    if (s->logged.load(std::memory_order_relaxed) < kMaxLines) logCall(s, args, n, ctx->ret);
}

void* makeThunk(Slot* s) {
    if (!g_thunks)
        g_thunks = static_cast<uint8_t*>(VirtualAlloc(nullptr, kThunkArea, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_thunks || g_thunkUsed + kThunkBytes > kThunkArea) return nullptr;
    uint8_t* t = g_thunks + g_thunkUsed;
    g_thunkUsed += kThunkBytes;
    void* entry = reinterpret_cast<void*>(&traceEntry);
    t[0] = 0x48, t[1] = 0xBA;  // mov rdx, slot
    memcpy(t + 2, &s, 8);
    t[10] = 0x48, t[11] = 0xB8;  // mov rax, traceEntry
    memcpy(t + 12, &entry, 8);
    t[20] = 0xFF, t[21] = 0xE0;  // jmp rax
    FlushInstructionCache(GetCurrentProcess(), t, kThunkBytes);
    return t;
}

// The slot of a native, its hook created (not enabled); null when it can't be hooked.
Slot* slotOf(uint64_t id) {
    auto it = g_slots.find(id);
    if (it != g_slots.end()) return it->second;
    void* target = nativeHandler(id);
    if (!target || nativeHooked(id)) return nullptr;  // PLAYER_PED_ID carries the tick
    auto s = new Slot;
    s->id = id;
    s->info = nativeInfo(id);
    s->target = target;
    void* thunk = makeThunk(s);
    void* tramp = nullptr;
    if (!thunk || MH_CreateHook(target, thunk, &tramp) != MH_OK) {
        delete s;  // its thunk, if any, is never jumped to
        return nullptr;
    }
    s->orig = reinterpret_cast<Handler>(tramp);
    g_slots[id] = s;
    return s;
}

size_t traced() {
    size_t n = 0;
    for (auto& [id, s] : g_slots) n += s->on;
    return n;
}

std::string countReport() {
    double secs = std::max<ULONGLONG>(1, GetTickCount64() - g_countStart) / 1000.0;
    std::vector<Slot*> v;
    int64_t total = 0;
    for (auto& [id, s] : g_slots)
        if (int64_t c = s->calls.load()) { v.push_back(s); total += c; }
    std::sort(v.begin(), v.end(), [](Slot* a, Slot* b) { return a->calls.load() > b->calls.load(); });
    char b[160];
    snprintf(b, sizeof(b), "count over %.1f s: %lld calls by game scripts to %zu natives (ours left out)", secs,
             static_cast<long long>(total), v.size());
    writeLine(b);
    for (auto s : v) {
        char name[24];
        char line[160];
        snprintf(line, sizeof(line), "%12lld  %10.1f/s  %s", static_cast<long long>(s->calls.load()),
                 s->calls.load() / secs, nameOf(s, name));
        writeLine(line);
    }
    std::string out = b;
    out += "; the list is in ViceTrace.log";
    return out;
}

}  // namespace

std::string traceNatives(const std::string& pattern) {
    if (g_countOnly) return "a count is running; untrace first";
    std::vector<uint64_t> ids;
    if (pattern.size() > 2 && pattern[0] == '0' && (pattern[1] == 'x' || pattern[1] == 'X')) {
        ids.push_back(strtoull(pattern.c_str(), nullptr, 16));
    } else {
        std::string p = pattern;
        for (auto& c : p) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        bool anywhere = !p.empty() && p[0] == '~';
        if (anywhere) p.erase(0, 1);
        bool prefix = !p.empty() && p.back() == '*';
        if (prefix) p.pop_back();
        size_t count;
        const NativeInfo* t = nativeTable(&count);
        for (size_t i = 0; i < count; i++)
            if (anywhere ? strstr(t[i].name, p.c_str()) != nullptr : prefix ? strncmp(t[i].name, p.c_str(), p.size()) == 0 : p == t[i].name) ids.push_back(t[i].id);
    }
    if (ids.empty()) return "no native matches " + pattern;
    size_t added = 0, skipped = 0;
    for (uint64_t id : ids) {
        if (traced() + added >= kMaxTraced) { skipped++; continue; }
        Slot* s = slotOf(id);
        if (!s) { skipped++; continue; }
        if (s->on) continue;
        s->logged = 0;
        s->calls = 0;
        {
            std::lock_guard<std::mutex> lock(s->seenLock);
            s->seen.clear();
        }
        MH_QueueEnableHook(s->target);
        s->on = true;
        added++;
    }
    if (added && MH_ApplyQueued() != MH_OK) return "hooking failed";
    if (added) writeLine("trace on: " + pattern);
    std::string r = "tracing " + std::to_string(traced()) + " natives (+" + std::to_string(added) + ") into ViceTrace.log";
    if (skipped) r += "; " + std::to_string(skipped) + " skipped (not bound, the tick's own hook, or over " +
                      std::to_string(kMaxTraced) + ")";
    return r;
}

// Opens or closes the log without touching the hooks; opening starts every native's distinct calls anew.
void traceGate(bool open) {
    if (open)
        for (auto& [id, s] : g_slots) {
            std::lock_guard<std::mutex> lock(s->seenLock);
            s->seen.clear();
            s->logged = 0;
        }
    g_gate = open;
}

std::string traceCountStart(int seconds) {
    if (traced()) traceStop();
    seconds = std::clamp(seconds, 1, 300);
    size_t count, hooked = 0;
    const NativeInfo* t = nativeTable(&count);
    g_countOnly = true;
    for (size_t i = 0; i < count; i++) {
        Slot* s = slotOf(t[i].id);
        if (!s) continue;
        s->calls = 0;
        MH_QueueEnableHook(s->target);
        s->on = true;
        hooked++;
    }
    if (MH_ApplyQueued() != MH_OK) {
        g_countOnly = false;
        return "hooking failed";
    }
    g_countStart = GetTickCount64();
    g_countEnd = g_countStart + seconds * 1000ull;
    return "counting calls to " + std::to_string(hooked) + " natives for " + std::to_string(seconds) + " s";
}

std::string traceStop() {
    std::vector<Slot*> on;
    for (auto& [id, s] : g_slots)
        if (s->on) { MH_QueueDisableHook(s->target); on.push_back(s); }
    if (on.empty()) return "nothing is traced";
    MH_ApplyQueued();
    for (auto s : on) s->on = false;
    if (g_countOnly.exchange(false)) return countReport();
    for (auto s : on) {
        char name[24];
        char b[160];
        snprintf(b, sizeof(b), "trace off: %s called %lld times, %d distinct calls logged", nameOf(s, name),
                 static_cast<long long>(s->calls.load()), std::min(s->logged.load(), kMaxLines));
        writeLine(b);
    }
    return "stopped tracing " + std::to_string(on.size()) + " natives; totals are in ViceTrace.log";
}

std::string traceStatus() {
    if (g_countOnly) {
        auto left = g_countEnd > GetTickCount64() ? (g_countEnd - GetTickCount64()) / 1000 : 0;
        return "counting every native, " + std::to_string(left) + " s left";
    }
    size_t n = traced();
    return n ? "tracing " + std::to_string(n) + " natives into ViceTrace.log" : "nothing is traced";
}

void traceTick() {
    if (!g_countOnly || GetTickCount64() < g_countEnd) return;
    std::string r = traceStop();
    consolePrint(r);
    showNotification("Native count done: see ViceTrace.log");
}
