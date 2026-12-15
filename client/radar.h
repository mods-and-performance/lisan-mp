// Defensive minimap/radar visibility guard, spawn-state diagnostics, and `/radar` dev command.
//
// Background (build 1794606036, Xbox Series 1.0.2.1):
// - GTA VI uses RDR2-generation data-bound Scaleform UI (CMinimap singleton at game+0x74FC260 via 0x178A960)
//   and has no corroborated DISPLAY_RADAR / DISPLAY_HUD native in natives-1794606036.json.
// - No client/ or vicehook/ code calls any HUD/radar-hiding native; however, freeroam::place() previously
//   teleported the player while the save-load establishing camera was still sweeping (IS_GAMEPLAY_CAM_RENDERING()
//   == FALSE), which can interrupt the game's load-in script before it restores the minimap.
// - This header separates pure testable logic (radar::*) from game-runtime hooks (included by vimp.cpp inside
//   its anonymous namespace when VIMP_RADAR_RUNTIME is defined).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace radar {

// Pure context for deciding whether defensive radar restoration should run on the current frame.
struct Context {
    bool freeroamOn = false;
    bool pedValid = false;
    bool loading = false;
    bool fadedIn = false;
    bool gameplayCam = false;
    bool cinematicCam = false;
    bool nuiFocused = false;
    bool menuOpen = false;
    bool interiorFade = false;  // interiors_rt active full-screen fade
    bool topCam = false;        // dev top_cam script camera active
};

// Pure state for the defensive radar guard and `/radar` dev toggle.
struct State {
    bool ensureEnabled = true;    // defensive ensure active in freeroam
    bool userHidden = false;      // `/radar off` deliberately turned radar off
    bool wasBlockedByUi = false;  // previous frame had a full-screen UI or camera transition open
    bool loggedWorldUp = false;
    bool loggedPlaced = false;
    uint64_t radarNative = 0;     // optional verified 64-bit native id from vimp.ini `radar_native` or `/radar native`
    bool radarNativeInvert = false;
};

// Returns true when no full-screen UI or scripted/loading transition is active and the radar should be visible.
inline bool isFullScreenUiOpen(const Context& c) {
    return c.loading || !c.fadedIn || c.nuiFocused || c.menuOpen || c.interiorFade || c.topCam || c.cinematicCam;
}

inline bool shouldEnsureVisible(const Context& c, const State& s) {
    if (!s.ensureEnabled || s.userHidden) return false;
    if (!c.pedValid) return false;
    if (isFullScreenUiOpen(c)) return false;
    if (!c.gameplayCam) return false;
    return true;
}

// Tracks transitions out of full-screen UI / loading / transitions so features that temporarily cover or hide
// the screen trigger a clean one-shot restore pulse when they close.
inline bool stepRestorePulse(const Context& c, State& s) {
    bool blocked = !c.pedValid || isFullScreenUiOpen(c) || !c.gameplayCam;
    bool pulse = s.wasBlockedByUi && !blocked && s.ensureEnabled && !s.userHidden;
    s.wasBlockedByUi = blocked;
    return pulse;
}

// Pure gate for freeroam::place() / population::clearAround(): wait until gameplay cam is rendering (and not
// cinematic cam) for `kGameplayCamHoldMs`, unless a killed story script already triggered `released` or
// `kCameraFallbackMs` has elapsed since `readySince` (so a custom save never stalls forever).
constexpr uint64_t kGameplayCamHoldMs = 1000;
constexpr uint64_t kCameraFallbackMs = 25000;

struct SpawnCamGate {
    uint64_t gpSince = 0;
    bool waitLogged = false;

    void reset() {
        gpSince = 0;
        waitLogged = false;
    }

    // Returns true when it is safe to run freeroam teleport / initial area clear.
    bool ready(bool gameplayCam, bool cinematicCam, bool storyReleased, uint64_t readySince, uint64_t now) {
        if (storyReleased) return true;
        if (gameplayCam && !cinematicCam) {
            if (!gpSince) gpSince = now;
            if (now - gpSince >= kGameplayCamHoldMs) return true;
        } else {
            gpSince = 0;
        }
        if (readySince && now >= readySince && now - readySince >= kCameraFallbackMs) return true;
        return false;
    }
};

// Candidate unnamed CMinimap / HUD bool natives on build 1794606036 for `/radar probe <idx> <0|1>`.
struct ProbeCandidate {
    uint64_t hash;
    const char* name;
    const char* note;
};

inline constexpr ProbeCandidate kProbeCandidates[] = {
    {0x1B95E258670B3C14ull, "HUD::_0x1B95E258670B3C14", "sets byte [CMinimap+0x460] (RVA 0x44C2820)"},
    {0x93987664031AED3Full, "MAP::_0x93987664031AED3F", "sets byte [CMinimap+0x486] (RVA 0x44C38B0)"},
    {0xA1EA197B49682366ull, "MAP::_0xA1EA197B49682366", "sets byte [CMinimap+0x488] (RVA 0x44C3CF0)"},
    {0xC153EA3E71DE8BD8ull, "HUD::_0xC153EA3E71DE8BD8", "queues UI/map event 4 (RVA 0x44C2870)"},
};
inline constexpr int kProbeCandidateCount = static_cast<int>(sizeof(kProbeCandidates) / sizeof(kProbeCandidates[0]));

enum class CmdKind { None, Toggle, On, Off, Status, Probe, SetNative, Help };

struct ParsedCmd {
    CmdKind kind = CmdKind::None;
    int probeIdx = -1;
    int probeVal = -1;
    uint64_t nativeHash = 0;
    bool nativeInvert = false;
};

inline std::string trim(const std::string& in) {
    size_t a = 0, b = in.size();
    while (a < b && (in[a] == ' ' || in[a] == '\t' || in[a] == '\r' || in[a] == '\n')) ++a;
    while (b > a && (in[b - 1] == ' ' || in[b - 1] == '\t' || in[b - 1] == '\r' || in[b - 1] == '\n')) --b;
    return in.substr(a, b - a);
}

inline ParsedCmd parseCommand(const std::string& line) {
    ParsedCmd out;
    std::string s = trim(line);
    if (s != "/radar" && s.rfind("/radar ", 0) != 0) return out;
    if (s == "/radar") {
        out.kind = CmdKind::Toggle;
        return out;
    }
    std::string arg = trim(s.substr(7));
    if (arg.empty() || arg == "toggle") {
        out.kind = CmdKind::Toggle;
    } else if (arg == "on" || arg == "1" || arg == "show") {
        out.kind = CmdKind::On;
    } else if (arg == "off" || arg == "0" || arg == "hide") {
        out.kind = CmdKind::Off;
    } else if (arg == "status" || arg == "state") {
        out.kind = CmdKind::Status;
    } else if (arg == "help" || arg == "?") {
        out.kind = CmdKind::Help;
    } else if (arg.rfind("probe ", 0) == 0) {
        std::string rest = trim(arg.substr(6));
        char* end1 = nullptr;
        long idx = std::strtol(rest.c_str(), &end1, 10);
        if (end1 != rest.c_str()) {
            while (*end1 == ' ' || *end1 == '\t') ++end1;
            char* end2 = nullptr;
            long val = std::strtol(end1, &end2, 10);
            if (end2 != end1 && idx >= 0 && idx < kProbeCandidateCount && (val == 0 || val == 1)) {
                out.kind = CmdKind::Probe;
                out.probeIdx = static_cast<int>(idx);
                out.probeVal = static_cast<int>(val);
                return out;
            }
        }
        out.kind = CmdKind::Help;
    } else if (arg.rfind("native ", 0) == 0) {
        std::string rest = trim(arg.substr(7));
        if (rest == "clear" || rest == "off" || rest == "0") {
            out.kind = CmdKind::SetNative;
            out.nativeHash = 0;
            return out;
        }
        char* end1 = nullptr;
        unsigned long long h = std::strtoull(rest.c_str(), &end1, 16);
        if (end1 != rest.c_str() && h != 0) {
            std::string tail = trim(end1);
            out.kind = CmdKind::SetNative;
            out.nativeHash = static_cast<uint64_t>(h);
            out.nativeInvert = (tail == "invert" || tail == "inv" || tail == "1");
            return out;
        }
        out.kind = CmdKind::Help;
    } else {
        out.kind = CmdKind::Help;
    }
    return out;
}

}  // namespace radar
