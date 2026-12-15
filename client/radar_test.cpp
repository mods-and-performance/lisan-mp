// Offline unit tests for client/radar.h: radar visibility policy, full-screen UI gating,
// restore pulse transitions, freeroam establishing-camera gate, and `/radar` command parsing.
#include "radar.h"

#include <cstdio>
#include <cstdlib>

static int g_fails = 0;

static void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fails;
    }
}

int main() {
    // 1. shouldEnsureVisible: true in freeroam when gameplay cam is active and no full-screen UI is open.
    {
        radar::Context c;
        c.freeroamOn = true;
        c.pedValid = true;
        c.fadedIn = true;
        c.gameplayCam = true;
        radar::State s;
        check(radar::shouldEnsureVisible(c, s), "visible in clean freeroam");

        c.nuiFocused = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed while NUI focused");
        c.nuiFocused = false;

        c.menuOpen = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed while F2 menu open");
        c.menuOpen = false;

        c.interiorFade = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed during interior fade overlay");
        c.interiorFade = false;

        c.loading = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed during loading screen");
        c.loading = false;

        c.fadedIn = false;
        check(!radar::shouldEnsureVisible(c, s), "suppressed while faded out");
        c.fadedIn = true;

        c.cinematicCam = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed during cinematic cam");
        c.cinematicCam = false;

        c.topCam = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed during dev top_cam");
        c.topCam = false;

        c.gameplayCam = false;
        check(!radar::shouldEnsureVisible(c, s), "suppressed while establishing/script cam renders");
        c.gameplayCam = true;

        s.userHidden = true;
        check(!radar::shouldEnsureVisible(c, s), "suppressed when /radar off");
        s.userHidden = false;

        s.ensureEnabled = false;
        check(!radar::shouldEnsureVisible(c, s), "suppressed when ensure disabled");
    }

    // 2. stepRestorePulse: fires exactly once when returning from full-screen UI / interior fade / transition.
    {
        radar::Context c;
        c.pedValid = true;
        c.fadedIn = true;
        c.gameplayCam = true;
        radar::State s;

        check(!radar::stepRestorePulse(c, s), "no pulse initially when already clear");
        c.interiorFade = true;
        check(!radar::stepRestorePulse(c, s), "no pulse while interior fade active");
        c.interiorFade = false;
        check(radar::stepRestorePulse(c, s), "pulse fires on first clear frame after interior fade");
        check(!radar::stepRestorePulse(c, s), "pulse does not repeat on subsequent clear frames");

        c.nuiFocused = true;
        check(!radar::stepRestorePulse(c, s), "no pulse while NUI focused");
        c.nuiFocused = false;
        s.userHidden = true;
        check(!radar::stepRestorePulse(c, s), "no pulse when user intentionally hid radar");
    }

    // 3. SpawnCamGate: waits for establishing cam to hand off to gameplay cam, with story-release and timeout fallbacks.
    {
        radar::SpawnCamGate g;
        uint64_t readySince = 10000;
        check(!g.ready(false, false, false, readySince, 13000), "waits while establishing cam active (3 s)");
        check(!g.ready(true, true, false, readySince, 14000), "waits while cinematic cam active");
        check(!g.ready(true, false, false, readySince, 15000), "starts hold timer on first gameplay cam frame");
        check(!g.ready(true, false, false, readySince, 15500), "still holding at 500 ms");
        check(g.ready(true, false, false, readySince, 16000), "ready after 1000 ms of stable gameplay cam");

        // Flicker resets hold timer.
        g.reset();
        check(!g.ready(true, false, false, readySince, 15000), "hold starts");
        check(!g.ready(false, false, false, readySince, 15400), "flicker clears hold");
        check(!g.ready(true, false, false, readySince, 16000), "new hold starts at 16000");
        check(g.ready(true, false, false, readySince, 17000), "ready 1000 ms after restart");

        // Story script release bypasses wait immediately.
        g.reset();
        check(g.ready(false, false, true, readySince, 13000), "storyReleased allows immediate placement");

        // 25 s safety fallback if gameplay cam never reports true.
        g.reset();
        check(!g.ready(false, false, false, readySince, readySince + radar::kCameraFallbackMs - 1), "still waiting before fallback");
        check(g.ready(false, false, false, readySince, readySince + radar::kCameraFallbackMs), "fallback triggers at 25 s");
    }

    // 4. `/radar` command parser.
    {
        auto p0 = radar::parseCommand("hello");
        check(p0.kind == radar::CmdKind::None, "non-radar chat ignored");
        auto p0b = radar::parseCommand("/radarx");
        check(p0b.kind == radar::CmdKind::None, "/radarx ignored");

        check(radar::parseCommand("/radar").kind == radar::CmdKind::Toggle, "/radar toggles");
        check(radar::parseCommand("/radar toggle").kind == radar::CmdKind::Toggle, "/radar toggle");
        check(radar::parseCommand("/radar on").kind == radar::CmdKind::On, "/radar on");
        check(radar::parseCommand("/radar 1").kind == radar::CmdKind::On, "/radar 1");
        check(radar::parseCommand("/radar off").kind == radar::CmdKind::Off, "/radar off");
        check(radar::parseCommand("/radar 0").kind == radar::CmdKind::Off, "/radar 0");
        check(radar::parseCommand("/radar status").kind == radar::CmdKind::Status, "/radar status");

        auto pr = radar::parseCommand("/radar probe 2 1");
        check(pr.kind == radar::CmdKind::Probe && pr.probeIdx == 2 && pr.probeVal == 1, "/radar probe 2 1");
        auto prBad = radar::parseCommand("/radar probe 9 1");
        check(prBad.kind == radar::CmdKind::Help, "out-of-range probe shows help");

        auto pn = radar::parseCommand("/radar native 0x1B95E258670B3C14 invert");
        check(pn.kind == radar::CmdKind::SetNative && pn.nativeHash == 0x1B95E258670B3C14ull && pn.nativeInvert,
              "/radar native hash invert");
        auto pnClr = radar::parseCommand("/radar native clear");
        check(pnClr.kind == radar::CmdKind::SetNative && pnClr.nativeHash == 0, "/radar native clear");
    }

    if (g_fails) {
        std::fprintf(stderr, "radar_test: %d failures\n", g_fails);
        return 1;
    }
    std::printf("radar_test: all checks passed\n");
    return 0;
}
