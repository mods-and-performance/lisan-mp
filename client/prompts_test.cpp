// prompts_pick logic (prompts_pick.h), no game.
#include <cstdio>

#include "prompts_pick.h"

static int failed = 0;

static void check(bool ok, const char* name) {
    if (!ok) {
        ++failed;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

int main() {
    using namespace prompts_pick;
    std::vector<Point> pts;
    Point a{1, {0, 0, 0}, 2.f, 0, true};
    Point b{2, {5, 0, 0}, 2.f, 0, true};
    pts.push_back(a);
    pts.push_back(b);
    // West of point a, facing east toward it.
    check(nearest(pts, -0.5f, 0.f, 0.f, 0, 1.f, 0.f, true) == 1, "nearest in radius facing");
    check(nearest(pts, 10.f, 0.f, 0.f, 0, 1.f, 0.f, true) == 0, "too far");
    check(nearest(pts, -0.5f, 0.f, 0.f, 0, -1.f, 0.f, true) == 0, "not facing");
    check(nearest(pts, -0.5f, 0.f, 0.f, 1, 1.f, 0.f, true) == 0, "wrong bucket");
    check(nearest(pts, -0.5f, 0.f, 0.f, 0, 1.f, 0.f, false) == 0, "not on foot");
    check(facingOk(0, 0, 1, 0, a.at), "facing center");
    if (failed) {
        std::fprintf(stderr, "%d failed\n", failed);
        return 1;
    }
    std::fprintf(stderr, "prompts_test: ok\n");
    return 0;
}