// autoplace_test: grid, scoring, assignment and JSON (autoplace.h), no game.
#include "autoplace.h"

#include <cstdio>
#include <cstring>

static int g_fail = 0;

static void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fail;
    }
}

int main() {
    using namespace autoplace;

    auto grid = ambrosiaGrid();
    check(grid.size() == 12, "ambrosia grid 3x4 cells");

    std::vector<Candidate> pool;
    Candidate door;
    door.kind = "door";
    door.pos = {-453.9f, 1160.7f, 6.0f};
    door.heading = 2.6f;
    door.modelKey = 1;
    door.sweepX = -460.f;
    door.sweepY = 1160.f;
    Candidate far;
    far.kind = "object";
    far.pos = {-1400.f, -300.f, 3.f};
    far.modelKey = 2;
    far.sweepX = -1400.f;
    far.sweepY = -300.f;
    mergeCandidate(pool, door);
    mergeCandidate(pool, door);
    check(pool.size() == 1, "dedupe candidates");

    Need bungalow;
    bungalow.id = "ambrosia-bungalow";
    bungalow.area = "Ambrosia";
    bungalow.label = "Bungalow door";
    bungalow.pointKind = "door";
    Need docks;
    docks.area = "Port Gellhorn";
    docks.label = "dock door";
    docks.pointKind = "door";

    check(score(bungalow, door) < score(bungalow, far), "Ambrosia door beats far object");
    check(score(docks, far) < score(docks, door), "Gellhorn need prefers Gellhorn coords");

    std::vector<Need> needs{bungalow, docks};
    std::vector<int> pick;
    int n = assign(needs, pool, pick);
    check(n == 1 && pick[0] == 0, "one distinct candidate matches closest need");

    std::string js = candidatesToJson(pool, "test");
    check(js.find("\"schema_version\": 1") != std::string::npos, "json schema");
    check(js.find("door") != std::string::npos, "json kind");

    std::fprintf(stderr, "autoplace_test: %d failures\n", g_fail);
    return g_fail ? 1 : 0;
}