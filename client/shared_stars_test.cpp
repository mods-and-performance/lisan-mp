// shared_stars_test: which stars are passed on to the crew (shared_stars.h), no game.
#include <cstdio>

#include "moved.h"
#include "shared_stars.h"

using namespace sharedstars;

int fails = 0;
void check(const char* what, bool ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++fails;
}

int main() {
    Pursuit p;
    check("quiet outside", !p.update(0, true, false, 0));
    check("unrelated stars do not start a robbery", !p.update(100, true, false, 1));
    check("enter building", p.update(500, true, true, 0));
    check("leave before dispatch", p.update(2500, true, false, 0));
    check("late wanted level", p.update(4000, true, false, 2));
    check("brief zero after leaving", p.update(6000, true, false, 0));
    check("pursuit continues outdoors", p.update(8000, true, false, 1));
    check("lost police", !p.update(13000, true, false, 0));
    check("robber outside", p.update(14000, true, true, 0));
    check("arrest overrides grace", !p.update(14100, false, true, 2));
    check("release clears grace", !p.update(14200, true, false, 0));
    State s;
    see(s, 2);
    check("a star of our own is ours", s.earned == 2);
    see(s, 1);
    check("fewer stars, fewer of our own", s.earned == 1);
    see(s, 0);

    asked(s, 3);
    check("asked for: raised at once, not again within a second", raise(s, true, 100) && !raise(s, true, 600) && raise(s, true, 1100));
    see(s, 1), see(s, 2), see(s, 3);
    check("what came with another's is not ours, however it climbs", s.earned == 0 && !s.want);
    check("there: not raised again", !raise(s, true, 9000));
    asked(s, 3);
    check("as many as we have already: nothing to do", !s.want);
    see(s, 4);
    check("past what came: our own doing", s.earned == 4);
    see(s, 0);
    see(s, 1);
    check("after it is over, the next is ours", s.earned == 1);

    s = State{};
    see(s, 2);
    asked(s, 4);
    raise(s, true, 0);
    see(s, 4);
    check("two of our own, the rest came", s.earned == 2);

    s = State{};
    asked(s, 2);
    int n = 0;
    for (uint64_t t = 0; t < 20000; t += 200) {
        see(s, 0);
        n += raise(s, true, t);
    }
    see(s, 1);
    check("the game will not: five tries, then ours again", n == kTries && s.earned == 1);

    s = State{};
    asked(s, 2);
    check("not while the police are off", !raise(s, false, 1));
    check("once they are on", raise(s, true, 1200));

    s = State{};
    asked(s, 3);
    see(s, 1);
    check("a star of our own before the game was asked for the others'", s.earned == 1 && s.want == 3);
    check("and the others' still come", raise(s, true, 0));
    see(s, 3);
    check("of which one is ours", s.earned == 1);

    s = State{};
    asked(s, 3);
    raise(s, true, 0);
    see(s, 3), see(s, 1), see(s, 2);
    check("given, fallen, and one more by our own doing", s.earned == 2);

    s = State{};
    asked(s, 4);
    raise(s, true, 0);
    asked(s, 3);
    check("a lower one does not take the place of one under way", s.want == 4 && s.tries == 1);
    asked(s, 5);
    check("a higher one does", s.want == 5 && raise(s, true, 1));
    see(s, 4), see(s, 5);
    check("none of it ours", s.earned == 0 && !s.want);
    see(s, 0);
    asked(s, 2);
    check("over, and wanted with another again later", raise(s, true, 100000));

    // Two players near each other, as the server passes it on: each rise of what one earned, once, to who has fewer.
    State a, b;
    int stars[2] = {2, 0}, had[2] = {0, 0}, passed = 0;
    for (uint64_t t = 0; t < 120000; t += 200) {
        if (t % 20000 == 19800)
            for (int& x : stars) x = std::max(0, x - 1);
        State* p[2] = {&a, &b};
        for (int i = 0; i < 2; ++i) {
            see(*p[i], stars[i]);
            if (raise(*p[i], true, t)) stars[i] = std::max(stars[i], p[i]->want);
        }
        for (int i = 0; i < 2; ++i) {
            int e = p[1 - i]->earned;
            had[i] = std::min(had[i], e);
            if (e > had[i]) {
                had[i] = e;
                if (stars[i] < e) asked(*p[i], e), ++passed;
            }
        }
    }
    check("two players do not keep each other wanted", !stars[0] && !stars[1] && passed == 1);

    const float at[3] = {10, 20, 30}, near_[3] = {10.5f, 20, 30.4f}, up[3] = {10, 20, 34}, off[3] = {14, 20, 30};
    check("a marker: the same place, another floor, another place", !moved::any(at, near_) && moved::any(at, up) && moved::any(at, off));
    check("only another place is news", !moved::place(at, up) && moved::place(at, off));
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
