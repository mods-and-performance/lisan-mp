// probes_test: gating, step order, stop cleanup, timeouts and joaat (probes.h), no game.
#include <cstdio>
#include <string>
#include <vector>

#include "probes.h"

using namespace probes;

int fails = 0;
void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++fails;
}

int main() {
    // 1. Off by default.
    {
        Config def{};
        check("off by default", !enabled(def) && !modelEnabled(def));
        StartContext soloOnFoot{true, true, 0};
        check("default config refuses start", canStart(def, soloOnFoot) == GateResult::Disabled);
    }

    // 2. One key alone is not enough.
    {
        StartContext soloOnFoot{true, true, 0};
        Config onlyDev{true, false, false};
        Config onlyProbes{false, true, false};
        Config onlyModel{false, false, true};
        Config devAndModelOnly{true, false, true};
        Config probesAndModelOnly{false, true, true};
        Config both{true, true, false};
        Config allThree{true, true, true};

        check("dev=1 alone is not enough", !enabled(onlyDev) && canStart(onlyDev, soloOnFoot) == GateResult::Disabled);
        check("pillar_probes=1 alone is not enough", !enabled(onlyProbes) && canStart(onlyProbes, soloOnFoot) == GateResult::Disabled);
        check("pillar_probes_model=1 alone is not enough", !enabled(onlyModel) && !modelEnabled(onlyModel));
        check("dev=1 + pillar_probes_model=1 without pillar_probes=1 is not enough",
              !enabled(devAndModelOnly) && !modelEnabled(devAndModelOnly));
        check("pillar_probes=1 + pillar_probes_model=1 without dev=1 is not enough",
              !enabled(probesAndModelOnly) && !modelEnabled(probesAndModelOnly));
        check("dev=1 + pillar_probes=1 enables probes but keeps model probe off",
              enabled(both) && !modelEnabled(both) && canStart(both, soloOnFoot) == GateResult::Allow);
        check("all three keys enable model probe too",
              enabled(allThree) && modelEnabled(allThree) && canStart(allThree, soloOnFoot) == GateResult::Allow);
    }

    // 3. Refusal with other players (bots included), or not on foot, or dead.
    {
        Config on{true, true, false};
        Runner r;
        r.cfg = on;
        check("refuses start with 1 other player",
              r.start(StartContext{true, true, 1}, 1000) == GateResult::OtherPlayers && !r.running);
        check("refuses start with 3 other players",
              r.start(StartContext{true, true, 3}, 1000) == GateResult::OtherPlayers && !r.running);
        check("refuses start while in vehicle",
              r.start(StartContext{false, true, 0}, 1000) == GateResult::NotOnFoot && !r.running);
        check("refuses start while dead",
              r.start(StartContext{true, false, 0}, 1000) == GateResult::Dead && !r.running);
    }

    // 4. Step ordering safest -> riskiest and model probe skipped unless pillar_probes_model=1.
    {
        Runner r;
        r.cfg = Config{true, true, false};
        std::vector<StepId> ran;
        std::vector<std::string> logs;
        int cleanups = 0;

        check("starts solo on foot", r.start(StartContext{true, true, 0}, 100) == GateResult::Allow && r.running);
        uint64_t t = 100;
        while (r.running) {
            r.tick(
                t,
                [&](StepId id, uint64_t, uint64_t, Resources&) -> StepResult {
                    ran.push_back(id);
                    return {Outcome::Ok, "simulated"};
                },
                [&](Resources&) { ++cleanups; },
                [&](const std::string& line) { logs.push_back(line); });
            t += 100;
        }
        bool orderOk = ran.size() == 5 &&
                       ran[0] == StepId::Witnesses &&
                       ran[1] == StepId::HandsUp &&
                       ran[2] == StepId::Trunk &&
                       ran[3] == StepId::Scenario &&
                       ran[4] == StepId::PropAttach;
        check("runs safest to riskiest and skips player_model when pillar_probes_model=0",
              orderOk && r.finished && r.results[static_cast<int>(StepId::PlayerModel)].outcome == Outcome::Skipped &&
              cleanups >= 1);
        check("logs end with probe: summary", !logs.empty() && logs.back().rfind("probe: summary", 0) == 0);
    }

    // 5. Stopping in the middle still cleans up allocated resources.
    {
        Runner r;
        r.cfg = Config{true, true, true};
        std::vector<std::string> logs;
        bool sawCarInCleanup = false;
        bool sawDoorInCleanup = false;
        int cleanups = 0;

        r.start(StartContext{true, true, 0}, 1000);
        auto cleanup = [&](Resources& res) {
            if (res.spawnedCar) sawCarInCleanup = true;
            if (res.carDoorOpened) sawDoorInCleanup = true;
            ++cleanups;
        };
        auto logFn = [&](const std::string& line) { logs.push_back(line); };

        // Step 0 (witnesses) ok, step 1 (hands_up) ok, step 2 (trunk) allocates car + opens door and stays pending.
        for (int i = 0; i < 3; ++i) {
            r.tick(
                1000 + static_cast<uint64_t>(i) * 100,
                [&](StepId id, uint64_t, uint64_t, Resources& res) -> StepResult {
                    if (id == StepId::Trunk) {
                        res.spawnedCar = true;
                        res.carDoorOpened = true;
                        return {Outcome::Pending, ""};
                    }
                    return {Outcome::Ok, "done"};
                },
                cleanup, logFn);
        }
        check("mid-run is inside trunk with active resources",
              r.running && r.cur == static_cast<int>(StepId::Trunk) && r.res.spawnedCar && r.res.carDoorOpened);

        bool stopped = r.stop(1500, cleanup, logFn);
        check("stopping in the middle cleans up car and door",
              stopped && !r.running && r.finished && r.stoppedByUser &&
              sawCarInCleanup && sawDoorInCleanup && !r.res.any() && cleanups >= 1);
        check("remaining steps marked skipped on stop",
              r.results[static_cast<int>(StepId::Trunk)].outcome == Outcome::Skipped &&
              r.results[static_cast<int>(StepId::Scenario)].outcome == Outcome::Skipped &&
              r.results[static_cast<int>(StepId::PropAttach)].outcome == Outcome::Skipped &&
              r.results[static_cast<int>(StepId::PlayerModel)].outcome == Outcome::Skipped);
        check("stop logs probe: summary", !logs.empty() && logs.back().rfind("probe: summary", 0) == 0);
    }

    // 6. Timeouts fail the hung step, trigger cleanup, and advance to the next step.
    {
        Runner r;
        r.cfg = Config{true, true, true};
        std::vector<std::string> logs;
        bool sawPropInTimeoutCleanup = false;
        bool sawModelStepRan = false;

        r.start(StartContext{true, true, 0}, 5000);
        auto cleanup = [&](Resources& res) {
            if (res.spawnedProp && res.propAttached) sawPropInTimeoutCleanup = true;
        };
        auto logFn = [&](const std::string& line) { logs.push_back(line); };

        uint64_t t = 5000;
        // Let step 0 (witnesses) hang past its 3000 ms timeout; let step 4 (prop_attach) hang with resources past 10000 ms.
        for (int iter = 0; iter < 50 && r.running; ++iter) {
            r.tick(
                t,
                [&](StepId id, uint64_t, uint64_t, Resources& res) -> StepResult {
                    if (id == StepId::Witnesses) return {Outcome::Pending, ""};
                    if (id == StepId::PropAttach) {
                        res.spawnedProp = true;
                        res.propAttached = true;
                        return {Outcome::Pending, ""};
                    }
                    if (id == StepId::PlayerModel) {
                        sawModelStepRan = true;
                        return {Outcome::Ok, "swapped-and-restored"};
                    }
                    return {Outcome::Ok, "ok"};
                },
                cleanup, logFn);
            t += 2000;
        }
        check("witnesses timed out as failed",
              r.results[static_cast<int>(StepId::Witnesses)].outcome == Outcome::Failed &&
              r.results[static_cast<int>(StepId::Witnesses)].details.find("timeout") != std::string::npos);
        check("prop_attach timed out and cleaned up attached prop",
              r.results[static_cast<int>(StepId::PropAttach)].outcome == Outcome::Failed &&
              sawPropInTimeoutCleanup);
        check("runner continued after timeouts through player_model to finish",
              !r.running && r.finished && sawModelStepRan &&
              r.results[static_cast<int>(StepId::PlayerModel)].outcome == Outcome::Ok);
    }

    // 7. joaat string hashing matches known hashes in this repo.
    {
        check("joaat(\"COP\") == 0xA49E591C", joaat("COP") == 0xA49E591Cu);
        check("joaat(\"skel_r_hand\") == 0xB35ABA83", joaat("skel_r_hand") == 0xB35ABA83u);
        check("joaat(\"SKEL_HEAD\") == 0x34C53E77 (case-insensitive)", joaat("SKEL_HEAD") == 0x34C53E77u);
    }

    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
