#include "world_sync.h"
#include <cstdio>
#include <initializer_list>

using namespace worldsync;
int main() {
    int bad = 0;
    auto check = [&](bool ok, const char* name) {
        std::printf("%s %s\n", ok ? "ok" : "FAILED", name);
        bad += !ok;
    };
    for (int fps : {8, 22, 44}) {
        Stall frozen, walking;
        int recovery = 0;
        bool jumped = false;
        for (int frame = 0; frame <= 5 * fps; ++frame) {
            int ms = frame * 1000 / fps;
            if (!recovery && frozen.recover(1000 + ms, 1777.5f, 1019.7f, 8.f)) recovery = ms;
            jumped |= walking.recover(1000 + ms, 1777.5f + ms / 1000.f, 1019.7f, 2.f);
        }
        std::printf("%d fps, stationary recovery %d ms\n", fps, recovery);
        check(recovery >= 1250 && recovery <= 1250 + 1000 / fps + 1 && !jumped, "recover stationary copy only");
    }
    Stall brief;
    brief.recover(1000, 1, 1, 3);
    brief.recover(2100, 1, 1, 1);
    check(!brief.recover(2400, 1, 1, 4), "close approach resets timer");
    check(seconds(24, 0, 0) < 0 && seconds(0, 60, 0) < 0 && seconds(0, 0, 60) < 0, "reject malformed time");
    check(delta(20, 86390) == 30 && delta(86390, 20) == -30, "midnight shortest difference");
    Clock c;
    c.observe(86390, 1000);
    c.applied(30000);
    c.observe(30040, 2000);
    c.applied(28100);
    c.observe(28120, 3000);
    check(c.original() == 50, "local elapsed time survives multiple corrections across midnight");
    c.applied(c.original());
    check(!c.adjustment && c.last == 50, "leaving undoes only our changes");
    c.applied(60000);
    check(!c.observe(1200, 4000) && c.original() == 1200, "story jump cancels previous adjustment");
    check(!c.observe(1220, 63999) && c.observe(1240, 64000), "one minute of local control");
    check(!reportLoss(1100, 5, false) && !reportLoss(1300, 1, false), "do not share transient disappearance");
    check(reportLoss(1200, 3, false) && reportLoss(200, 1, true), "confirmed removal and paid pickup");
    return bad ? 1 : 0;
}
