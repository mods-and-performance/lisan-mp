#include "selftest.h"
#include <cstdio>
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)
int main() {
    using namespace tour;
    CHECK(bankReply("Player 4 bank: 1000000", 4));
    CHECK(!bankReply("Player 4 bank: 10000000", 4));
    CHECK(!bankReply("Player 4 bank: 1000000", 1));
    Runner r;
    for (Step s : {Radar, Open, Left, Right, Actions, Bank, Door, Buy, Enter, Exit, CloseMenu, Phone, Hold}) {
        CHECK(r.step == s);
        r.sent = true;
        r.advance(s != Bank, 100);
        CHECK(!r.sent && !r.expired(16099) && r.expired(16100));
    }
    CHECK(r.answer(true) == "[lisan-phone] render calls ok");
    for (unsigned i = 0; i < 13; ++i) {
        CHECK(r.step == App && r.app == i);
        auto old = r.answer(true);
        r.advance(i != 1, 200);
        if (i != 12) CHECK(old != r.answer(true));
    }
    for (Step s : {ClosePhone, Emote, Scripts}) {
        CHECK(r.step == s);
        r.advance(true, 300);
    }
    r.advance(false, 400);
    CHECK(r.step == Done && r.pass == 27 && r.fail == 2);
}
