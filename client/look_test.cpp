// look.h with no game: clothes and paint to nodes and back, and the order of the steps when a copy is dressed.
#include "look.h"

#include <cstdio>

int g_bad = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "BAD ", what);
    g_bad += !ok;
}

int main() {
    using namespace look;
    Clothes sample{{0x89abcdef, 0xffffffff}, {3, 0}};
    check(decode(encode(sample)) == sample && encode(sample)[0] == 0xef, "outfit blob round trip");
    check(decode({1}).empty() && decode(std::vector<uint8_t>(8)).empty() &&
          decode(std::vector<uint8_t>(584, 1)).empty(), "invalid outfits rejected");
    OutfitChanges changes;
    Clothes partial{{3, 0}};
    check(!changes.changed(sample) && !changes.changed(partial) && changes.changed(partial) &&
          !changes.changed(partial), "publish stable edits once");
    changes.baseline = true;
    check(!changes.changed(sample) && !changes.changed(sample) &&
          !changes.changed(partial) && changes.changed(partial), "restore does not echo, subsequent edits do");
    Paint p{0x12345678u, 0xFEDCBA98u, 7}, q;
    check(read(pack(p), q) && p == q && !read({1, 2, 3}, q), "paint there and back");

    Clothes c;
    for (uint32_t i = 0; i < 33; ++i) c.push_back({0x80000000u + i * 77, i % 5});
    auto nodes = pack(c);
    bool small = true;
    for (auto& n : nodes) small = small && n.size() <= 200;
    check(nodes.size() == 2 && small, "33 pieces fit two nodes");
    Inbox in;
    Clothes out;
    check(!in.take(NODE_CLOTHES + 1, nodes[1], out), "the second node alone is not all");
    check(in.take(NODE_CLOTHES, nodes[0], out) && out == c, "with the first it is");
    Clothes d = c;
    d[2].variant = 9;
    auto other = pack(d);
    check(!in.take(NODE_CLOTHES, other[0], out), "half of something else is not mixed in");
    check(in.take(NODE_CLOTHES + 1, other[1], out) && out == d, "then that is all there");
    check(lacks(d, c) == 1 && lacks(c, c) == 0, "what is missing");
    Clothes few(c.begin(), c.begin() + 4);
    check(in.take(NODE_CLOTHES, pack(few)[0], out) && out == few, "fewer clothes: one node is enough, the old second is left alone");
    check(pack(Clothes(200, Piece{1, 1})).size() == kNodes, "never more than there is room for");
    std::vector<uint8_t> broken = nodes[0];
    broken[10] ^= 1;
    Inbox in2;
    in2.take(NODE_CLOTHES + 1, nodes[1], out);
    check(!in2.take(NODE_CLOTHES, broken, out) && !in2.take(NODE_CLOTHES, {}, out) && !in2.take(3, nodes[0], out), "broken ones are refused");

    Dressing g;
    g.fresh(1000);
    check(!g.reveal(2499) && g.reveal(2500), "bound the wait for missing outfit data");
    g.wants(5);
    check(!g.reveal(kRevealMs - 1) && g.reveal(kRevealMs), "bound the wait while loading");
    check(g.next(1500) == WAIT_ && g.next(2000) == MAKE, "a new copy settles first");
    g.made(true, 2000);
    check(g.next(2100) == ASK, "then it loads");
    g.loaded();
    check(g.next(2200) == PUT_ON, "then it is put on");
    g.putOn(true, 2200);
    check(g.next(2300) == WAIT_ && g.next(3700) == CHECK, "then looked at");
    g.seen(0, 5);
    check(g.reveal(2700), "verified outfit shows before timeout");
    check(g.next(5000) == WAIT_ && g.next(10200) == LET_GO, "held a while");
    g.letGo(10200);
    check(g.next(20000) == WAIT_, "all on: finished");
    g.wants(6);
    check(g.next(20000) == MAKE, "other clothes: again");

    Dressing h;
    h.wants(9);
    int made = 0;
    for (uint64_t t = 1; t < 200000; t += 100) {
        switch (h.next(t)) {
        case MAKE: ++made, h.made(true, t); break;
        case LET_GO: h.letGo(t); break;
        default: break;
        }
    }
    check(made == kTries, "one that never loads is given up");
    Dressing k;
    k.wants(9);
    made = 0;
    int left[] = {10, 10, 4, 4};
    for (uint64_t t = 1; t < 200000; t += 100) {
        switch (k.next(t)) {
        case MAKE: ++made, k.made(true, t); break;
        case ASK: k.loaded(); break;
        case PUT_ON: k.putOn(true, t); break;
        case CHECK: k.seen(left[made - 1], 9); break;
        case LET_GO: k.letGo(t); break;
        default: break;
        }
    }
    check(made == 2, "again only while it helps");
    Dressing retry;
    retry.wants(17);
    retry.seen(-1, 17);
    check(retry.done != 17 && !retry.reveal(3000), "unreadable first check gets a retry");
    retry.seen(-1, 17);
    check(retry.done == 17 && !retry.verified(), "repeated unreadable check stops without claiming success");
    std::printf(g_bad ? "%d BAD\n" : "all ok\n", g_bad);
    return g_bad ? 1 : 0;
}
