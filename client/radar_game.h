// Game-runtime integration for client/radar.h:
// - Logs radar / camera / HUD / CMinimap state at spawn (world ready + after freeroam spawn placement).
// - Runs a defensive per-frame ensure pass when no full-screen UI is open (unlocks minimap angle on restore
//   transitions; if `radar_native=0x...` is configured in vimp.ini or via `/radar native`, invokes it each frame).
// - Implements the `/radar` dev command (dev=1): toggle, on, off, status, probe <0..3> <0|1>, native <0xHASH|clear>.
//
// Included by vimp.cpp inside its anonymous namespace, after freeroam.h and gphone.h.
#pragma once

namespace radar_rt {

radar::State g;
bool g_loaded = false;
bool g_haveMinimapSnap = false;

// Read-only snapshot of CMinimap (game+0x74FC260, build 1794606036) for spawn & /radar diagnostics.
struct MinimapSnap {
    uint64_t ptr = 0;
    uint8_t f40c = 0, f40d = 0, f412 = 0, f452 = 0;
    uint8_t f460 = 0, f486 = 0, f487 = 0, f488 = 0;
    uint32_t f4bc = 0;
    uint8_t f500 = 0, f501 = 0;
    bool ok = false;

    bool sameFlags(const MinimapSnap& o) const {
        return ok == o.ok && ptr == o.ptr && f40c == o.f40c && f40d == o.f40d && f412 == o.f412 && f452 == o.f452 &&
               f460 == o.f460 && f486 == o.f486 && f487 == o.f487 && f488 == o.f488 && f4bc == o.f4bc &&
               f500 == o.f500 && f501 == o.f501;
    }
};
MinimapSnap g_lastSnap;

bool readU8(uintptr_t a, uint8_t& v) {
    __try {
        v = *reinterpret_cast<const uint8_t*>(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

MinimapSnap readMinimap() {
    MinimapSnap m;
    if (getGameVersion() != 1794606036u) return m;
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!base) return m;
    uint64_t p = 0;
    if (!readU64(base + 0x74FC260, p) || !plausiblePtr(p)) return m;
    m.ptr = p;
    bool ok = readU8(p + 0x40C, m.f40c) && readU8(p + 0x40D, m.f40d) && readU8(p + 0x412, m.f412) &&
              readU8(p + 0x452, m.f452) && readU8(p + 0x460, m.f460) && readU8(p + 0x486, m.f486) &&
              readU8(p + 0x487, m.f487) && readU8(p + 0x488, m.f488) && readU32(p + 0x4BC, m.f4bc) &&
              readU8(p + 0x500, m.f500) && readU8(p + 0x501, m.f501);
    m.ok = ok;
    return m;
}

bool guardedBoolNative(uint64_t hash, bool val) {
    if (!hash || !nativeExists(hash)) return false;
    __try {
        vh::invoke<void>(hash, val ? TRUE : FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guardedUnlockMinimapAngle() {
    if (!nativeExists(0xE8643D5FAC8C2171ull)) return false;
    __try {
        HUD::UNLOCK_MINIMAP_ANGLE();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int guardedGameplayCam() {
    if (!nativeExists(0xB7CB1BED799F158Eull)) return -1;
    __try {
        return CAM::IS_GAMEPLAY_CAM_RENDERING() ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int guardedCinematicCam() {
    if (!nativeExists(0xCE552407408387F8ull)) return -1;
    __try {
        return CAM::IS_CINEMATIC_CAM_RENDERING() ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int guardedWaypoint() {
    if (!nativeExists(0x3954A11BDFD4E440ull)) return -1;
    __try {
        return HUD::IS_WAYPOINT_ACTIVE() ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int guardedInterior(Ped me) {
    if (!me.valid() || !nativeExists(0xA89B909E4BE89767ull)) return -1;
    __try {
        return INTERIOR::GET_INTERIOR_FROM_ENTITY(me);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

radar::Context buildContext(Ped me) {
    radar::Context c;
    c.freeroamOn = freeroam::g.on;
    c.pedValid = me.valid();
    c.loading = DLC::GET_IS_LOADING_SCREEN_ACTIVE() != 0;
    c.fadedIn = CAM::IS_SCREEN_FADED_IN() != 0;
    int gp = guardedGameplayCam();
    int ci = guardedCinematicCam();
    c.gameplayCam = (gp != 0);   // treat unavailable native (-1) as true so guard stays usable
    c.cinematicCam = (ci == 1);
    c.nuiFocused = nui::focused();
    c.menuOpen = ui::g_menuOpen;
    c.interiorFade = interiors_rt::g.tr.busy();
    c.topCam = g_cfg.topCam > 0.0f;
    return c;
}

void load() {
    g_loaded = true;
    g.ensureEnabled = iniString("radar_ensure", "1") != "0";
    std::string nat = iniString("radar_native", "");
    if (!nat.empty()) {
        char* end = nullptr;
        unsigned long long h = std::strtoull(nat.c_str(), &end, 16);
        if (end != nat.c_str() && h != 0) {
            g.radarNative = static_cast<uint64_t>(h);
            g.radarNativeInvert = iniString("radar_native_invert", "0") == "1";
        }
    }
    logf("radar: guard %s%s (native 0x%016llX, invert %d)", g.ensureEnabled ? "on" : "off",
         g_cfg.dev ? ", /radar dev command enabled" : "", static_cast<unsigned long long>(g.radarNative),
         static_cast<int>(g.radarNativeInvert));
}

void logState(const char* when, Ped me, const radar::Context& c) {
    int gp = guardedGameplayCam();
    int ci = guardedCinematicCam();
    int wp = guardedWaypoint();
    int intr = guardedInterior(me);
    MinimapSnap m = readMinimap();
    if (m.ok) {
        logf("radar: %s: gpCam=%d cineCam=%d fadedIn=%d loading=%d interior=%d nuiFocus=%d menu=%d intFade=%d "
             "wp=%d ensure=%d hidden=%d | CMinimap=%p f40c=%u f40d=%u f412=%u f452=%u f460=%u f486=%u f487=%u "
             "f488=%u f4bc=%u f500=%u f501=%u",
             when, gp, ci, static_cast<int>(c.fadedIn), static_cast<int>(c.loading), intr,
             static_cast<int>(c.nuiFocused), static_cast<int>(c.menuOpen), static_cast<int>(c.interiorFade), wp,
             static_cast<int>(g.ensureEnabled), static_cast<int>(g.userHidden),
             reinterpret_cast<void*>(static_cast<uintptr_t>(m.ptr)), m.f40c, m.f40d, m.f412, m.f452, m.f460, m.f486,
             m.f487, m.f488, m.f4bc, m.f500, m.f501);
    } else {
        logf("radar: %s: gpCam=%d cineCam=%d fadedIn=%d loading=%d interior=%d nuiFocus=%d menu=%d intFade=%d "
             "wp=%d ensure=%d hidden=%d | CMinimap=unavailable",
             when, gp, ci, static_cast<int>(c.fadedIn), static_cast<int>(c.loading), intr,
             static_cast<int>(c.nuiFocused), static_cast<int>(c.menuOpen), static_cast<int>(c.interiorFade), wp,
             static_cast<int>(g.ensureEnabled), static_cast<int>(g.userHidden));
    }
    g_lastSnap = m;
    g_haveMinimapSnap = m.ok;
}

void applyRadarNative(bool show) {
    if (!g.radarNative) return;
    bool arg = g.radarNativeInvert ? !show : show;
    if (!guardedBoolNative(g.radarNative, arg)) {
        logf("radar: configured native 0x%016llX(%d) failed or missing; clearing",
             static_cast<unsigned long long>(g.radarNative), static_cast<int>(arg));
        g.radarNative = 0;
    }
}

void step(Ped me, uint64_t now) {
    if (!g_loaded) load();
    radar::Context c = buildContext(me);

    // Log radar state at spawn: once when the world first fades in, and again once gameplay cam / freeroam placement completes.
    if (!g.loggedWorldUp && c.pedValid && !c.loading && c.fadedIn) {
        g.loggedWorldUp = true;
        logState("world-up", me, c);
    }
    if (!g.loggedPlaced && c.pedValid && !c.loading && c.fadedIn && c.gameplayCam && !c.cinematicCam &&
        (!freeroam::g.on || freeroam::g.placed || !(freeroam::g.haveLocalSpawn || freeroam::g.serverSpawn))) {
        g.loggedPlaced = true;
        logState("spawn-ready", me, c);
        if (g.ensureEnabled && !g.userHidden) {
            guardedUnlockMinimapAngle();
            applyRadarNative(true);
        }
    }

    // One-shot restore pulse when leaving loading / interior fade / NUI focus / F2 menu / cinematic cam.
    if (radar::stepRestorePulse(c, g)) {
        guardedUnlockMinimapAngle();
        applyRadarNative(true);
    }

    // Defensive per-frame ensure when no full-screen UI is open.
    if (radar::shouldEnsureVisible(c, g)) {
        applyRadarNative(true);
    } else if (g.userHidden && c.pedValid && !c.loading) {
        applyRadarNative(false);
    }

    // Periodically watch CMinimap flag transitions (1 Hz) so any game-side hide is captured in vimp.log.
    static uint64_t lastWatch = 0;
    if (c.pedValid && !c.loading && now - lastWatch >= 1000) {
        lastWatch = now;
        MinimapSnap m = readMinimap();
        if (m.ok && (!g_haveMinimapSnap || !m.sameFlags(g_lastSnap))) {
            logState("flags-changed", me, c);
        }
    }
}

// `/radar` dev command (dev=1): toggle, on, off, status, probe <0..3> <0|1>, native <0xHASH|clear>.
bool command(const std::string& line, bool dev, Ped me) {
    radar::ParsedCmd cmd = radar::parseCommand(line);
    if (cmd.kind == radar::CmdKind::None) return false;
    if (!dev) {
        ui::notice("/radar", "needs dev=1 in vimp.ini", kit::kWarn);
        return true;
    }
    if (!g_loaded) load();
    radar::Context c = buildContext(me);

    switch (cmd.kind) {
        case radar::CmdKind::Toggle:
            g.userHidden = !g.userHidden;
            if (!g.userHidden) {
                g.ensureEnabled = true;
                guardedUnlockMinimapAngle();
                applyRadarNative(true);
            } else {
                applyRadarNative(false);
            }
            logState(g.userHidden ? "cmd-off" : "cmd-on", me, c);
            ui::notice("/radar", g.userHidden ? "hidden (defensive ensure paused)" : "shown (defensive ensure on)",
                       g.userHidden ? kit::kWarn : kit::kLime);
            return true;
        case radar::CmdKind::On:
            g.userHidden = false;
            g.ensureEnabled = true;
            guardedUnlockMinimapAngle();
            applyRadarNative(true);
            logState("cmd-on", me, c);
            ui::notice("/radar", "shown (defensive ensure on)", kit::kLime);
            return true;
        case radar::CmdKind::Off:
            g.userHidden = true;
            applyRadarNative(false);
            logState("cmd-off", me, c);
            ui::notice("/radar", "hidden (defensive ensure paused)", kit::kWarn);
            return true;
        case radar::CmdKind::Status:
            logState("cmd-status", me, c);
            ui::notice("/radar",
                       std::string(g.userHidden ? "off" : (g.ensureEnabled ? "on" : "ensure-off")) +
                           (c.gameplayCam ? ", gpCam=1" : ", gpCam=0") + " (see vimp.log)",
                       kit::kIce);
            return true;
        case radar::CmdKind::Probe: {
            const auto& cand = radar::kProbeCandidates[cmd.probeIdx];
            logState("probe-before", me, c);
            bool ok = guardedBoolNative(cand.hash, cmd.probeVal != 0);
            logf("radar: probe #%d %s(0x%016llX, %d) -> %s (%s)", cmd.probeIdx, cand.name,
                 static_cast<unsigned long long>(cand.hash), cmd.probeVal, ok ? "ok" : "failed/missing", cand.note);
            logState("probe-after", me, c);
            ui::notice("/radar probe",
                       std::string("#") + std::to_string(cmd.probeIdx) + " (" + std::to_string(cmd.probeVal) + "): " +
                           (ok ? "called" : "failed"),
                       ok ? kit::kIce : kit::kDanger);
            return true;
        }
        case radar::CmdKind::SetNative:
            g.radarNative = cmd.nativeHash;
            g.radarNativeInvert = cmd.nativeInvert;
            logf("radar: radar_native set to 0x%016llX (invert %d, exists %d)",
                 static_cast<unsigned long long>(g.radarNative), static_cast<int>(g.radarNativeInvert),
                 g.radarNative ? static_cast<int>(nativeExists(g.radarNative)) : 0);
            if (g.radarNative && !g.userHidden) applyRadarNative(true);
            ui::notice("/radar native", g.radarNative ? "updated (see vimp.log)" : "cleared", kit::kIce);
            return true;
        case radar::CmdKind::Help:
        default:
            logf("radar: usage: /radar [on|off|toggle|status|probe <0..%d> <0|1>|native <0xHASH [invert]|clear>]",
                 radar::kProbeCandidateCount - 1);
            for (int i = 0; i < radar::kProbeCandidateCount; ++i) {
                const auto& cand = radar::kProbeCandidates[i];
                logf("radar:   probe %d = %s (0x%016llX) - %s", i, cand.name,
                     static_cast<unsigned long long>(cand.hash), cand.note);
            }
            ui::notice("/radar", "use /radar [on|off|status|probe 0..3 0|1]", kit::kIce);
            return true;
    }
}

}  // namespace radar_rt
