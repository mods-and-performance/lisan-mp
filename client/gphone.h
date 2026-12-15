// gphone.h: research probe for the game's own phone (docs/GAME-PHONE.md). dev=1 only, chat command /gphone.
//
// What one session in game must answer: how the phone opens, which script runs it, which natives its UI goes
// through (data binding, UI events, UI apps), which controls it reads, and which prop goes in the hand. Then
// whether we can open it ourselves. And a phone drawn by us (ViceHook's overlay, pad input), for comparison.
//
//   /gphone            what is there: ViceHook exports, the phone task now, natives bound
//   /gphone watch      on/off: log every change of the phone task, pad buttons, candidate controls, scripts
//                      started and stopped, objects near the hands (the phone prop)
//   /gphone trace      on/off: hook the UI and pad natives (gphone_ids.inc); log their calls while the phone is
//                      open (and a 4 s baseline with it closed first) into ViceTrace.log, between our markers
//   /gphone count [s]  ViceHook's `trace count` over every native (default 8 s), through ViceConsole.run
//   /gphone open [ctl NAME|0xHASH | key]   try to open the game's phone from code
//   /gphone ui         on/off: our phone-styled overlay with pad input
// F7 (while watch or trace is on): "the phone is open now" by hand, when the task check does not see it.
//
// The parsing, the control names and the trace windows have no game in them (gphone_test.cpp). The rest is
// compiled only inside vimp.cpp (after natives.h, where VH_API is defined).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gphone {

// ---- commands -------------------------------------------------------------------------------------------------
enum class Kind { NotOurs, Status, Watch, Trace, Count, Open, Ui, Help };

struct Cmd {
    Kind kind = Kind::NotOurs;
    std::string a, b;   // up to two words after the verb
    int seconds = 8;    // count
    std::string label;  // count: a word for the report ("closed", "open")
};

inline std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::string w;
    for (char c : s) {
        if (c == ' ' || c == '\t') {
            if (!w.empty()) out.push_back(w), w.clear();
        } else {
            w += c;
        }
    }
    if (!w.empty()) out.push_back(w);
    return out;
}

inline std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return s;
}

// "/gphone ..." or "gphone ..." (a keyboard whose / the chat missed).
inline Cmd parse(const std::string& line) {
    Cmd c;
    std::vector<std::string> w = words(line);
    if (w.empty() || (lower(w[0]) != "/gphone" && lower(w[0]) != "gphone")) return c;
    std::string verb = w.size() > 1 ? lower(w[1]) : "";
    if (w.size() > 2) c.a = w[2];
    if (w.size() > 3) c.b = w[3];
    if (verb.empty() || verb == "status") c.kind = Kind::Status;
    else if (verb == "watch") c.kind = Kind::Watch;
    else if (verb == "trace") c.kind = Kind::Trace;
    else if (verb == "open") c.kind = Kind::Open;
    else if (verb == "ui") c.kind = Kind::Ui;
    else if (verb == "count") {
        c.kind = Kind::Count;
        bool number = !c.a.empty() && c.a.find_first_not_of("0123456789") == std::string::npos;
        if (number) {
            int s = std::atoi(c.a.c_str());
            c.seconds = s < 2 ? 2 : (s > 60 ? 60 : s);
            c.label = c.b;
        } else {
            c.label = c.a;
        }
    } else c.kind = Kind::Help;
    return c;
}

// Lowercase Jenkins one-at-a-time, as RAGE hashes names (probes::joaat, scripts.cpp).
inline uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); p && *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 32);
        h += c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// A control given as a name (hashed) or as 0xHASH.
inline uint32_t controlHash(const std::string& s) {
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 16));
    return joaat(s.c_str());
}

// Controls the watch polls (GTA V's and RDR 2's names; none is known for this build). INPUT_MOVE_* first: walking
// moves them, which tells us whether hashing names works here at all.
inline const std::vector<const char*>& controlNames() {
    static const std::vector<const char*> v = {
        "INPUT_MOVE_LR", "INPUT_MOVE_UD", "INPUT_PHONE", "INPUT_OPEN_PHONE", "INPUT_PHONE_OPEN", "INPUT_CELLPHONE_UP",
        "INPUT_CELLPHONE_DOWN", "INPUT_CELLPHONE_LEFT", "INPUT_CELLPHONE_RIGHT", "INPUT_CELLPHONE_SELECT",
        "INPUT_CELLPHONE_CANCEL", "INPUT_CELLPHONE_OPTION", "INPUT_CELLPHONE_EXTRA_OPTION", "INPUT_CELLPHONE_SCROLL_FORWARD",
        "INPUT_CELLPHONE_SCROLL_BACKWARD", "INPUT_CELLPHONE_CAMERA_FOCUS_LOCK", "INPUT_CELLPHONE_CAMERA_GRID",
        "INPUT_CELLPHONE_CAMERA_SELFIE", "INPUT_CELLPHONE_CAMERA_DOF", "INPUT_CELLPHONE_CAMERA_EXPRESSION",
        "INPUT_FRONTEND_UP", "INPUT_FRONTEND_DOWN", "INPUT_FRONTEND_LEFT", "INPUT_FRONTEND_RIGHT", "INPUT_FRONTEND_ACCEPT",
        "INPUT_FRONTEND_CANCEL", "INPUT_FRONTEND_SELECT", "INPUT_FRONTEND_PAUSE", "INPUT_FRONTEND_PAUSE_ALTERNATE",
        "INPUT_GAME_MENU_UP", "INPUT_GAME_MENU_DOWN", "INPUT_GAME_MENU_LEFT", "INPUT_GAME_MENU_RIGHT", "INPUT_GAME_MENU_ACCEPT",
        "INPUT_GAME_MENU_CANCEL", "INPUT_GAME_MENU_OPTION", "INPUT_GAME_MENU_TAB_LEFT", "INPUT_GAME_MENU_TAB_RIGHT",
        "INPUT_QUICK_SELECT_PHONE", "INPUT_INTERACTION_MENU", "INPUT_SELECT_WEAPON", "INPUT_OPEN_WHEEL_MENU",
        "INPUT_CONTEXT", "INPUT_CONTEXT_SECONDARY", "INPUT_ENTER", "INPUT_JUMP", "INPUT_SPRINT", "INPUT_DUCK",
    };
    return v;
}

// Script names the watch tries on each script it sees start (GTA V's phone scripts and likely variants).
inline const std::vector<const char*>& scriptNames() {
    static const std::vector<const char*> v = {
        "cellphone_controller", "cellphone_flashhand", "dialogue_handler", "appcontacts", "apptextmessage", "appemail",
        "appinternet", "appcamera", "appsettings", "appmpemail", "appbroadcast", "appjipmp", "appsidetask", "apptrackify",
        "appchecklist", "appextraction", "appbusiness", "appsecuroserv", "appvlsi", "appfixersecurity", "appmedia",
        "appbikerbusiness", "apparcadebusiness", "appmusic", "phone", "phone_controller", "phonecontroller", "cellphone",
        "smartphone", "phone_app", "phoneapp", "app_controller", "appcontroller", "phone_ui", "phoneui", "mobile_phone",
        "mobilephone", "phone_manager", "phonemanager", "ui_phone", "uiphone", "app_messages", "app_contacts", "app_bank",
        "app_camera", "app_browser", "app_social", "app_maps", "app_settings", "app_shop", "app_store", "messages", "contacts",
        "bank", "camera", "browser", "social", "maps", "settings", "shop", "store", "fleeca", "maze_bank", "lifeinvader",
    };
    return v;
}

inline const char* scriptName(uint32_t hash) {
    for (const char* n : scriptNames())
        if (joaat(n) == hash) return n;
    return nullptr;
}

// ---- trace windows --------------------------------------------------------------------------------------------
// Off -> Arming (hooks go on a batch a frame) -> Baseline (log open 4 s, the phone must be closed) -> Waiting (log
// closed) -> Capture (log open while the phone is open, and 1.5 s after) -> Waiting ... Each opening of the log
// starts every native's distinct calls anew (vhTraceGate), so a window shows all a phone opening calls.
enum class Phase { Off, Arming, Baseline, Waiting, Capture };

struct TraceWindow {
    static constexpr uint64_t kBaselineMs = 4000, kTailMs = 1500;
    Phase phase = Phase::Off;
    uint64_t since = 0, closedAt = 0;
    int captures = 0;

    struct Out {
        bool gateChange = false, gateOpen = false;
        std::string marker;  // a line for ViceTrace.log, empty for none
    };

    void start(uint64_t now) { phase = Phase::Arming, since = now, captures = 0; }
    Out stop() {
        Out o;
        if (phase == Phase::Off) return o;
        o.gateChange = true, o.gateOpen = false;
        o.marker = "=== gphone: trace off after " + std::to_string(captures) + " captures";
        phase = Phase::Off;
        return o;
    }
    // Every frame: `armed` once every hook is on, `open` the phone now.
    Out step(bool armed, bool open, uint64_t now) {
        Out o;
        switch (phase) {
            case Phase::Off: break;
            case Phase::Arming:
                if (!armed) break;
                phase = Phase::Baseline, since = now;
                o.gateChange = true, o.gateOpen = true;
                o.marker = open ? "=== gphone: baseline begin (WARNING: the phone is open)" : "=== gphone: baseline begin";
                break;
            case Phase::Baseline:
                if (now - since < kBaselineMs) break;
                phase = Phase::Waiting, since = now;
                o.gateChange = true, o.gateOpen = false;
                o.marker = "=== gphone: baseline end";
                break;
            case Phase::Waiting:
                if (!open) break;
                phase = Phase::Capture, since = now, closedAt = 0, ++captures;
                o.gateChange = true, o.gateOpen = true;
                o.marker = "=== gphone: capture " + std::to_string(captures) + " begin (phone open)";
                break;
            case Phase::Capture:
                if (open) { closedAt = 0; break; }
                if (!closedAt) { closedAt = now; break; }
                if (now - closedAt < kTailMs) break;
                phase = Phase::Waiting, since = now;
                o.gateChange = true, o.gateOpen = false;
                o.marker = "=== gphone: capture " + std::to_string(captures) + " end (phone closed)";
                break;
        }
        return o;
    }
};

// ---- our phone (the overlay) ------------------------------------------------------------------------------------
struct Row {
    const char* title;
    const char* detail;
    const char* button;  // a green button on the right, or null
};

inline const std::vector<Row>& demoRows() {
    static const std::vector<Row> v = {
        {"Messages", "2 new", nullptr},
        {"Bank", "$12,400 in the bank", nullptr},
        {"Contacts", "8 people, 3 online", nullptr},
        {"Shop: burner phone", "$150", "BUY"},
        {"Shop: lockpick", "$40", "BUY"},
    };
    return v;
}

// Pad and keys to the selected row. Returns the new selection; `pressed` the row chosen (-1 none).
struct Nav {
    int sel = 0;
    int step(bool up, bool down, bool accept, int rows, int& pressed) {
        pressed = -1;
        if (rows <= 0) return sel = 0;
        if (up) sel = (sel + rows - 1) % rows;
        if (down) sel = (sel + 1) % rows;
        if (accept) pressed = sel;
        return sel;
    }
};

}  // namespace gphone

#ifdef VH_API
// ---- in game (vimp.cpp) ---------------------------------------------------------------------------------------------
namespace gphone {

struct Id { uint64_t id; const char* name; };
const Id kTraced[] = {
#include "gphone_ids.inc"
};

template <class F> bool guard(F f) {
    __try { f(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

using TraceFn = BOOL (*)(const char*);
using GateFn = void (*)(BOOL);
using PadFn = BOOL (*)(VhPad*);
HMODULE vhModule() { return GetModuleHandleA("ViceHook.dll"); }
TraceFn traceFn() { return reinterpret_cast<TraceFn>(GetProcAddress(vhModule(), "vhTrace")); }
GateFn gateFn() { return reinterpret_cast<GateFn>(GetProcAddress(vhModule(), "vhTraceGate")); }
PadFn padFn() { return reinterpret_cast<PadFn>(GetProcAddress(vhModule(), "getPadState")); }

// ViceHook's folder (ViceTrace.log, ViceConsole.run).
std::wstring vhFolder() {
    wchar_t p[MAX_PATH] = {};
    if (!vhModule() || !GetModuleFileNameW(vhModule(), p, MAX_PATH)) return L"";
    std::wstring s = p;
    size_t k = s.find_last_of(L"\\/");
    return k == std::wstring::npos ? L"" : s.substr(0, k);
}

// A line in ViceTrace.log, in ViceHook's own format, so tools/gphone_report.py reads both alike.
void traceMarker(const std::string& line) {
    std::wstring dir = vhFolder();
    if (dir.empty()) return;
    if (FILE* f = _wfsopen((dir + L"\\ViceTrace.log").c_str(), L"a", _SH_DENYNO)) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line.c_str());
        fclose(f);
    }
    logf("gphone: %s", line.c_str());
}

struct State {
    bool watch = false, ui = false, manualOpen = false;
    // the phone, as the watch sees it
    int task0 = -1, task1 = -1;
    bool open = false;
    uint64_t openedAt = 0;
    WORD pad = 0;
    std::vector<uint32_t> held;  // controls pressed last frame (watch)
    std::set<std::pair<int, uint32_t>> threads;
    std::map<uintptr_t, uint64_t> byHand;  // objects within reach of the hands
    uint64_t slowAt = 0;
    // trace
    TraceWindow win;
    size_t armed = 0, hooked = 0, refused = 0;
    // open
    int openStage = 0;  // 0 idle, 1 control, 2 key
    uint32_t openCtl = 0;
    std::string openHow;
    uint64_t openAt = 0;
    bool openWas = false, keyDown = false, keyDone = false;
    // our phone
    Nav nav;
    WORD uiPad = 0;
    int lastPressed = -1;
    uint64_t pressedAt = 0;
};
State g;

// The task check both ways (its bool's meaning is not known). -1: the call faulted.
int phoneTask(Ped me, bool flag) {
    BOOL r = FALSE;
    if (!guard([&] { r = vh::invoke<BOOL>(0x7D0DA88AD501AD08ull, me, flag ? TRUE : FALSE); })) return -1;
    return r ? 1 : 0;
}

void status(Ped me) {
    size_t bound = 0;
    for (const Id& n : kTraced) bound += nativeExists(n.id) ? 1 : 0;
    std::wstring dir = vhFolder();
    logf("gphone: status: vhTrace %s, vhTraceGate %s, getPadState %s, ViceHook folder '%s'", traceFn() ? "yes" : "NO",
         gateFn() ? "yes" : "NO", padFn() ? "yes" : "NO", kit::narrow(dir).c_str());
    logf("gphone: status: %zu of %zu traced natives bound in this game; phone task (ped,false)=%d (ped,true)=%d", bound,
         sizeof(kTraced) / sizeof(kTraced[0]), phoneTask(me, false), phoneTask(me, true));
    logf("gphone: status: watch %d, trace phase %d (%d captures), ui %d", (int)g.watch, (int)g.win.phase, g.win.captures, (int)g.ui);
    ui::notice("/gphone", "task " + std::to_string(phoneTask(me, false)) + "/" + std::to_string(phoneTask(me, true)) + ", " +
                              std::to_string(bound) + " UI natives bound; more in vimp.log", kit::kIce);
}

// ---- the watch -------------------------------------------------------------------------------------------------
const char* padName(WORD bit) {
    switch (bit) {
        case 0x0001: return "DPAD_UP";
        case 0x0002: return "DPAD_DOWN";
        case 0x0004: return "DPAD_LEFT";
        case 0x0008: return "DPAD_RIGHT";
        case 0x0010: return "START";
        case 0x0020: return "BACK";
        case 0x0040: return "LEFT_THUMB";
        case 0x0080: return "RIGHT_THUMB";
        case 0x0100: return "LB";
        case 0x0200: return "RB";
        case 0x1000: return "A";
        case 0x2000: return "B";
        case 0x4000: return "X";
        case 0x8000: return "Y";
    }
    return "?";
}

void scanThreads(bool logIt) {
    std::set<std::pair<int, uint32_t>> is;
    guard([&] {
        vh::invoke<void>(0x232797B2C6C7D147ull);  // SCRIPT_THREAD_ITERATOR_RESET
        for (int k = 0; k < 512; ++k) {
            int id = vh::invoke<int>(0x817C8283C31C04E9ull);  // SCRIPT_THREAD_ITERATOR_GET_NEXT_THREAD_ID
            if (!id) break;
            is.insert({id, vh::invoke<uint32_t>(0xCA4D7C2F8DB34762ull, id)});  // _GET_HASH_OF_THREAD
        }
    });
    if (logIt) {
        for (auto& t : is)
            if (!g.threads.count(t)) {
                const char* n = scriptName(t.second);
                logf("gphone: script + %08X (thread %d)%s%s%s", t.second, t.first, n ? " = " : "", n ? n : "", g.open ? " [phone open]" : "");
            }
        for (auto& t : g.threads)
            if (!is.count(t)) logf("gphone: script - %08X (thread %d)%s", t.second, t.first, g.open ? " [phone open]" : "");
    }
    g.threads.swap(is);
}

// Objects within 0.9 m of either hand: the phone prop (its model key) when the phone comes out.
void scanHands(Ped me, bool logIt) {
    float hands[3][3] = {};
    bool have = false;
    guard([&] {
        Vector3 c = vh::invoke<Vector3>(0x6C660BB25792A0F9ull, me, FALSE);  // GET_ENTITY_COORDS
        hands[2][0] = c.x, hands[2][1] = c.y, hands[2][2] = c.z + 0.3f;  // chest height, if the bones are not GTA V's
        for (int i = 0; i < 2; ++i) {
            // SKEL_L_Hand / SKEL_R_Hand in GTA V's skeleton; a wrong bone gives the ped's origin, still near enough.
            Vector3 p = vh::invoke<Vector3>(0xBF1794B1E83F8039ull, me, i ? 57005 : 18905, vec(0, 0, 0));  // GET_PED_BONE_COORDS
            hands[i][0] = p.x, hands[i][1] = p.y, hands[i][2] = p.z;
        }
        have = true;
    });
    if (!have) return;
    std::map<uintptr_t, uint64_t> is;
    for (uintptr_t e : poolEntries(4, 16384)) {
        float at[3];
        if (!heist::entityAt(e, at)) continue;
        if (heist::gap(at, hands[0]) > 0.9f && heist::gap(at, hands[1]) > 0.9f && heist::gap(at, hands[2]) > 1.1f) continue;
        is[e] = heist::entityKey(e);
    }
    if (logIt) {
        for (auto& [e, k] : is)
            if (!g.byHand.count(e)) logf("gphone: object + 0x%016llX near the hands%s", (unsigned long long)k, g.open ? " [phone open]" : "");
        for (auto& [e, k] : g.byHand)
            if (!is.count(e)) logf("gphone: object - 0x%016llX%s", (unsigned long long)k, g.open ? " [phone open]" : "");
    }
    g.byHand.swap(is);
}

void watchStep(Ped me, uint64_t now) {
    // The phone task, every frame.
    int t0 = phoneTask(me, false), t1 = phoneTask(me, true);
    if (t0 != g.task0 || t1 != g.task1) {
        logf("gphone: phone task (ped,false) %d -> %d, (ped,true) %d -> %d", g.task0, t0, g.task1, t1);
        g.task0 = t0, g.task1 = t1;
    }
    // Pad edges.
    if (PadFn pad = padFn()) {
        VhPad p{};
        if (pad(&p)) {
            WORD down = p.buttons & ~g.pad, up = g.pad & ~p.buttons;
            for (WORD bit = 1; bit; bit = static_cast<WORD>(bit << 1)) {
                if (down & bit) logf("gphone: pad + %s%s", padName(bit), g.open ? " [phone open]" : "");
                if (up & bit) logf("gphone: pad - %s", padName(bit));
            }
            g.pad = p.buttons;
        }
    }
    // Candidate controls, both control groups (0 the player's, 2 the menus' in RDR 2).
    std::vector<uint32_t> held;
    for (const char* n : controlNames()) {
        uint32_t h = joaat(n);
        for (int grp : {0, 2}) {
            BOOL pressed = FALSE;
            float v = 0;
            guard([&] {
                pressed = vh::invoke<BOOL>(0x6A8DA5B50C5DE432ull, grp, h);  // IS_CONTROL_PRESSED
                v = vh::invoke<float>(0xACD84A9C13C36472ull, grp, h);         // GET_CONTROL_NORMAL
            });
            bool on = pressed || v > 0.5f || v < -0.5f;
            uint32_t key = h ^ static_cast<uint32_t>(grp);
            if (on) held.push_back(key);
            bool was = std::find(g.held.begin(), g.held.end(), key) != g.held.end();
            if (on && !was) logf("gphone: control + %s (group %d, %08X, value %.2f)%s", n, grp, h, v, g.open ? " [phone open]" : "");
            if (!on && was) logf("gphone: control - %s (group %d)", n, grp);
        }
    }
    g.held.swap(held);
    // Scripts and the hands, four times a second.
    if (now >= g.slowAt) {
        g.slowAt = now + 250;
        scanThreads(true);
        scanHands(me, true);
    }
}

// ---- trace ---------------------------------------------------------------------------------------------------
void traceToggle(uint64_t now) {
    if (g.win.phase != Phase::Off) {
        TraceWindow::Out o = g.win.stop();
        if (GateFn gate = gateFn()) gate(FALSE);
        traceMarker(o.marker);
        ui::notice("/gphone", "trace off (the hooks stay until the game restarts; logging is closed)", kit::kIce);
        return;
    }
    if (!traceFn() || !gateFn()) {
        ui::notice("/gphone", "this ViceHook has no vhTrace/vhTraceGate", kit::kDanger);
        logf("gphone: trace: ViceHook.dll exports vhTrace %d, vhTraceGate %d", (int)(traceFn() != nullptr), (int)(gateFn() != nullptr));
        return;
    }
    gateFn()(FALSE);  // nothing logged while the hooks go on
    g.armed = g.hooked = g.refused = 0;
    g.win.start(now);
    traceMarker("=== gphone: trace arming " + std::to_string(sizeof(kTraced) / sizeof(kTraced[0])) + " natives");
    ui::notice("/gphone", "trace: arming; keep the phone CLOSED for the baseline", kit::kIce);
}

void traceStep(bool open, uint64_t now) {
    constexpr size_t kTotal = sizeof(kTraced) / sizeof(kTraced[0]), kPerFrame = 40;  // MinHook stops every thread per batch
    if (g.win.phase == Phase::Arming && g.armed < kTotal) {
        TraceFn tr = traceFn();
        for (size_t i = 0; i < kPerFrame && g.armed < kTotal; ++i, ++g.armed) {
            if (!nativeExists(kTraced[g.armed].id)) { ++g.refused; continue; }
            char pat[24];
            snprintf(pat, sizeof pat, "0x%016llX", (unsigned long long)kTraced[g.armed].id);
            (tr && tr(pat)) ? ++g.hooked : ++g.refused;
        }
        if (GateFn gate = gateFn()) gate(FALSE);  // vhTrace leaves the log as it was; keep it closed while arming
        if (g.armed == kTotal) logf("gphone: trace: %zu natives hooked, %zu refused or unbound", g.hooked, g.refused);
    }
    TraceWindow::Out o = g.win.step(g.armed >= kTotal, open, now);
    if (o.gateChange)
        if (GateFn gate = gateFn()) gate(o.gateOpen ? TRUE : FALSE);
    if (!o.marker.empty()) {
        traceMarker(o.marker);
        if (o.marker.find("baseline end") != std::string::npos)
            ui::notice("/gphone", "trace ready: open the phone, use an app, close it", kit::kOk);
    }
}

// ---- count (ViceHook's console, through ViceConsole.run) ---------------------------------------------------------
void count(int seconds, const std::string& label) {
    std::wstring dir = vhFolder();
    if (dir.empty()) { ui::notice("/gphone", "ViceHook's folder not found", kit::kDanger); return; }
    std::string tag = label.empty() ? (g.open ? "phone-open" : "phone-closed") : label;
    FILE* f = _wfsopen((dir + L"\\ViceConsole.run").c_str(), L"w", _SH_DENYNO);
    if (!f) { ui::notice("/gphone", "could not write ViceConsole.run", kit::kDanger); return; }
    fprintf(f, "# gphone count %s\ntrace count %d\n", tag.c_str(), seconds);
    fclose(f);
    traceMarker("=== gphone: count " + tag + " " + std::to_string(seconds) + " s (ViceConsole.run)");
    if (g.win.phase != Phase::Off) logf("gphone: count: ViceHook stops our trace hooks to count; /gphone trace twice to arm again");
    ui::notice("/gphone", "counting every native for " + std::to_string(seconds) + " s (" + tag + ")", kit::kIce);
}

// ---- open the game's phone from code ----------------------------------------------------------------------------
void keyTap(WORD vk, bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyA(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (vk == VK_UP ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof in);
}

void openStart(const Cmd& c, uint64_t now) {
    std::string how = lower(c.a);
    g.openWas = g.open;
    g.openAt = now;
    g.keyDown = g.keyDone = false;
    if (how == "key") {
        g.openStage = 2;
        g.openHow = "key";
    } else {
        g.openStage = 1;
        g.openCtl = controlHash(how == "ctl" && !c.b.empty() ? c.b : "INPUT_PHONE");
        g.openHow = how == "ctl" ? "ctl " + c.b : "ctl INPUT_PHONE, then key";
    }
    logf("gphone: open: trying %s (phone open now: %d)", g.openHow.c_str(), (int)g.open);
}

void openStep(uint64_t now) {
    if (!g.openStage) return;
    uint64_t t = now - g.openAt;
    if (g.open && !g.openWas) {
        logf("gphone: open: the phone OPENED %llu ms after %s", (unsigned long long)t, g.openStage == 1 ? "SET_CONTROL_VALUE_NEXT_FRAME" : "the Up key");
        ui::notice("/gphone", std::string("phone opened by ") + (g.openStage == 1 ? "the control" : "the Up key"), kit::kOk);
        if (g.keyDown) keyTap(VK_UP, false), g.keyDown = false;
        g.openStage = 0;
        return;
    }
    if (g.openStage == 1) {
        if (t < 300) {  // a held press, as long as a person's tap
            BOOL ok = FALSE;
            guard([&] { ok = vh::invoke<BOOL>(0x045C4FA1175DA798ull, 0, g.openCtl, 1.0f); });  // SET_CONTROL_VALUE_NEXT_FRAME
            if (t < 20) logf("gphone: open: SET_CONTROL_VALUE_NEXT_FRAME(0, %08X, 1.0) -> %d", g.openCtl, (int)ok);
        } else if (t > 1500) {
            logf("gphone: open: the control did not open it");
            if (g.openHow.find("then key") == std::string::npos) { g.openStage = 0; ui::notice("/gphone", "not opened", kit::kDanger); return; }
            g.openStage = 2, g.openAt = now, g.keyDown = g.keyDone = false;
        }
        return;
    }
    // Stage 2: VIctory turns the arrow keys into the d-pad: Up held 150 ms, game in front.
    if (!g.keyDown && !g.keyDone) {
        if (!gameInFront()) { logf("gphone: open: the game is not in front: no key"); g.openStage = 0; return; }
        keyTap(VK_UP, true);
        g.keyDown = true;
        logf("gphone: open: Up key down");
    } else if (g.keyDown && t >= 150) {
        keyTap(VK_UP, false);
        g.keyDown = false, g.keyDone = true;
    } else if (t > 1800) {
        logf("gphone: open: the Up key did not open it either");
        ui::notice("/gphone", "not opened", kit::kDanger);
        g.openStage = 0;
    }
}

// ---- our phone ---------------------------------------------------------------------------------------------------
void uiFrame(uint64_t now) {
    if (!g.ui) return;
    // Input: pad edges (getPadState sees it even while blocked from the game) and the arrow keys.
    WORD b = 0;
    if (PadFn pad = padFn()) {
        VhPad p{};
        if (pad(&p)) b = p.buttons;
    }
    WORD down = b & ~g.uiPad;
    g.uiPad = b;
    bool up = (down & 0x0001) || (GetAsyncKeyState(VK_UP) & 1);
    bool dn = (down & 0x0002) || (GetAsyncKeyState(VK_DOWN) & 1);
    bool ok = (down & 0x1000) || (GetAsyncKeyState(VK_RETURN) & 1);
    bool back = (down & 0x2000) || (GetAsyncKeyState(VK_BACK) & 1);
    blockGameInput(VH_BLOCK_PAD_NAV);
    if (back) {
        g.ui = false;
        logf("gphone: ui: closed with B");
        return;
    }
    int pressed = -1;
    const std::vector<Row>& rows = demoRows();
    g.nav.step(up, dn, ok, static_cast<int>(rows.size()), pressed);
    if (pressed >= 0) {
        g.lastPressed = pressed, g.pressedAt = now;
        logf("gphone: ui: chose '%s'", rows[pressed].title);
    }

    // A phone at the bottom right, in design pixels (kit::u).
    float w = kit::u(330), h = kit::u(600), x = kit::W - w - kit::u(60), y = kit::H - h - kit::u(70);
    kit::rect(x - kit::u(8), y - kit::u(8), w + kit::u(16), h + kit::u(16), 0x050607, 0.96f);  // the body
    kit::rect(x, y, w, h, kit::kNight2, 1.0f);                                                  // the screen
    SYSTEMTIME st;
    GetLocalTime(&st);
    char clock[8];
    snprintf(clock, sizeof clock, "%02d:%02d", st.wHour, st.wMinute);
    kit::text(clock, x + kit::u(16), y + kit::u(10), kit::u(15), kit::BOLD, kit::kSand);
    kit::text("VI:MP", x + w - kit::u(16), y + kit::u(10), kit::u(15), kit::BOLD, kit::kLime, 1.0f, 2);
    kit::logo(x + kit::u(16), y + kit::u(44), kit::u(30), kit::kLime, false);
    kit::text("Apps", x + kit::u(16) + kit::logoWidth(kit::u(30)) + kit::u(10), y + kit::u(46), kit::u(24), kit::XBOLD, kit::kSand);
    float ry = y + kit::u(96), rh = kit::u(78);
    for (size_t i = 0; i < rows.size(); ++i) {
        bool sel = static_cast<int>(i) == g.nav.sel;
        float yy = ry + i * (rh + kit::u(6));
        kit::rect(x + kit::u(10), yy, w - kit::u(20), rh, sel ? 0x2A3036 : 0x14171A, 1.0f);
        if (sel) kit::rect(x + kit::u(10), yy, kit::u(4), rh, kit::kLime, 1.0f);
        kit::text(rows[i].title, x + kit::u(24), yy + kit::u(12), kit::u(19), kit::BOLD, kit::kSand);
        kit::text(rows[i].detail, x + kit::u(24), yy + kit::u(42), kit::u(15), kit::SEMI, kit::kMist);
        if (rows[i].button) {
            bool flash = g.lastPressed == static_cast<int>(i) && now - g.pressedAt < 600;
            float bw = kit::u(70), bh = kit::u(34), bx = x + w - kit::u(20) - bw, by = yy + (rh - bh) / 2;
            kit::rect(bx, by, bw, bh, flash ? kit::kSand : kit::kOk, 1.0f);
            kit::text(rows[i].button, bx + bw / 2, by + kit::u(7), kit::u(16), kit::XBOLD, kit::kNight0, 1.0f, 1, false);
        }
    }
    kit::text("D-pad: move   A: choose   B: close", x + w / 2, y + h - kit::u(30), kit::u(13), kit::SEMI, kit::kMist2, 1.0f, 1);
}

// ---- every frame (dev=1) -------------------------------------------------------------------------------------
void step(Ped me, uint64_t now) {
    bool busy = g.watch || g.win.phase != Phase::Off || g.openStage;
    if (busy && (GetAsyncKeyState(VK_F7) & 1)) {
        g.manualOpen = !g.manualOpen;
        logf("gphone: F7: phone marked %s by hand", g.manualOpen ? "OPEN" : "closed");
    }
    if (busy && me.valid()) {
        int t0 = phoneTask(me, false), t1 = phoneTask(me, true);
        bool open = t0 == 1 || t1 == 1 || g.manualOpen;
        if (open != g.open) {
            logf("gphone: phone %s (task %d/%d, F7 %d)", open ? "OPEN" : "closed", t0, t1, (int)g.manualOpen);
            if (open) g.openedAt = now;
            g.open = open;
        }
        if (g.watch) watchStep(me, now);
    }
    traceStep(g.open, now);
    openStep(now);
    uiFrame(now);
}

// A chat line: ours if it starts with /gphone.
bool command(const std::string& line, bool dev, Ped me, uint64_t now) {
    Cmd c = parse(line);
    if (c.kind == Kind::NotOurs) return false;
    if (!dev) {
        ui::notice("/gphone", "a research tool: needs dev=1 in vimp.ini", kit::kDanger);
        return true;
    }
    switch (c.kind) {
        case Kind::Status: status(me); break;
        case Kind::Watch:
            g.watch = !g.watch;
            if (g.watch) {
                g.task0 = g.task1 = -1, g.held.clear();
                scanThreads(false);
                if (me.valid()) scanHands(me, false);
                logf("gphone: watch on: %zu scripts running", g.threads.size());
            } else {
                logf("gphone: watch off");
            }
            ui::notice("/gphone", g.watch ? "watch on: open and use the phone; F7 marks it open by hand" : "watch off", kit::kIce);
            break;
        case Kind::Trace: traceToggle(now); break;
        case Kind::Count: count(c.seconds, c.label); break;
        case Kind::Open: openStart(c, now); break;
        case Kind::Ui:
            g.ui = !g.ui, g.nav.sel = 0, g.uiPad = 0xFFFF;  // no edge from a button already down
            logf("gphone: ui %s", g.ui ? "on" : "off");
            break;
        default:
            ui::notice("/gphone", "status | watch | trace | count [s] [label] | open [ctl NAME|key] | ui", kit::kIce);
            break;
    }
    return true;
}

}  // namespace gphone
#endif  // VH_API
