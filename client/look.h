// How a person is dressed and how a car is painted, between games (docs/PROTOCOL.md, nodes 8 to 11), and the order of
// the steps when a copy is dressed. No game in here: look_test.cpp tries it; clothes.h does it in the game.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace look {

enum : uint8_t { NODE_PAINT = 8, NODE_CLOTHES = 9 };  // clothes: 9, 10 and 11, a node holds 200 bytes
constexpr int kNodes = 3, kPerNode = 24, kMost = kNodes * kPerNode;

// ---- a car ----------------------------------------------------------------------------------------------------------
// The game's number for its variant, paint and fitted parts together, and the paint of its two colours (0: not known).
struct Paint {
    uint32_t preset = 0, first = 0, second = 0;
    bool operator==(const Paint& o) const { return preset == o.preset && first == o.first && second == o.second; }
    bool known() const { return preset || first || second; }
};
inline void put32(std::vector<uint8_t>& d, uint32_t v) {
    for (int i = 0; i < 4; ++i) d.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
inline uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
inline std::vector<uint8_t> pack(const Paint& p) {
    std::vector<uint8_t> d;
    put32(d, p.preset), put32(d, p.first), put32(d, p.second);
    return d;
}
inline bool read(const std::vector<uint8_t>& d, Paint& p) {
    if (d.size() < 12) return false;
    p = {get32(&d[0]), get32(&d[4]), get32(&d[8])};
    return true;
}

// ---- a person -------------------------------------------------------------------------------------------------------
// What the game says they wear: pieces, each with its variant.
struct Piece {
    uint32_t item = 0, variant = 0;
    bool operator==(const Piece& o) const { return item == o.item && variant == o.variant; }
    uint64_t key() const { return item | static_cast<uint64_t>(variant) << 32; }
};
using Clothes = std::vector<Piece>;

constexpr uint8_t kOutfit = 19;
inline std::vector<uint8_t> encode(const Clothes& pieces) {
    std::vector<uint8_t> bytes;
    for (auto p : pieces) put32(bytes, p.item), put32(bytes, p.variant);
    return bytes;
}
inline Clothes decode(const std::vector<uint8_t>& bytes) {
    Clothes pieces;
    if (bytes.size() % 8 || bytes.size() > kMost * 8) return {};
    for (size_t i = 0; i < bytes.size(); i += 8) {
        auto item = get32(bytes.data() + i);
        if (!item) return {};
        pieces.push_back({item, get32(bytes.data() + i + 4)});
    }
    return pieces;
}

// Do not echo a restored outfit: the game can omit incompatible pieces.
struct OutfitChanges {
    Clothes previous, published;
    bool baseline = false;
    bool changed(const Clothes& current) {
        if (baseline) {
            published = current;
            baseline = false;
        }
        if (previous != current) {
            previous = current;
            return false;
        }
        if (published == current) return false;
        published = current;
        return true;
    }
};

// Never 0. The same pieces in another order are other clothes: the game's order is kept.
inline uint32_t sum(const Clothes& c) {
    uint32_t h = 0x9E3779B9u ^ static_cast<uint32_t>(c.size());
    for (auto& p : c)
        for (uint32_t v : {p.item, p.variant}) h = (h ^ v) * 0x01000193u, h ^= h >> 15;
    return h ? h : 1;
}
// One entry for each node used. Each: u8 nodes, u8 pieces in all, u32 sum, then (u32 item, u32 variant) pairs.
inline std::vector<std::vector<uint8_t>> pack(Clothes c) {
    if (c.size() > kMost) c.resize(kMost);
    uint32_t s = sum(c);
    size_t nodes = std::max<size_t>(1, (c.size() + kPerNode - 1) / kPerNode);
    std::vector<std::vector<uint8_t>> out(nodes);
    for (size_t n = 0; n < nodes; ++n) {
        out[n] = {static_cast<uint8_t>(nodes), static_cast<uint8_t>(c.size())};
        put32(out[n], s);
        for (size_t i = n * kPerNode; i < std::min(c.size(), (n + 1) * kPerNode); ++i) put32(out[n], c[i].item), put32(out[n], c[i].variant);
    }
    return out;
}
// The nodes as they come, in any order, some of them perhaps still of what was worn before.
struct Inbox {
    std::vector<uint8_t> node[kNodes];
    // True: `out` is all of it.
    bool take(uint8_t which, const std::vector<uint8_t>& d, Clothes& out) {
        if (which < NODE_CLOTHES || which >= NODE_CLOTHES + kNodes || d.size() < 6 || (d.size() - 6) % 8) return false;
        node[which - NODE_CLOTHES] = d;
        const auto& a = node[0];
        if (a.empty() || a[0] < 1 || a[0] > kNodes) return false;
        Clothes c;
        for (int n = 0; n < a[0]; ++n) {
            const auto& b = node[n];
            if (b.empty() || std::memcmp(a.data(), b.data(), 6)) return false;
            for (size_t i = 6; i < b.size(); i += 8) c.push_back({get32(&b[i]), get32(&b[i + 4])});
        }
        if (c.size() != a[1] || sum(c) != get32(&a[2])) return false;
        out = std::move(c);
        return true;
    }
};
// How many pieces of `want` are not in `have`.
inline int lacks(const Clothes& want, const Clothes& have) {
    return static_cast<int>(std::count_if(want.begin(), want.end(), [&](const Piece& p) { return std::find(have.begin(), have.end(), p) == have.end(); }));
}

// ---- dressing one copy ----------------------------------------------------------------------------------------------
// The game loads an outfit before it can be put on, and what is put on is kept a while before it is let go of. What is
// missing after that is tried again while it helps.
constexpr uint64_t kSettleMs = 1000;   // a copy just made
constexpr uint64_t kLoadMs = 10000;    // longest wait for the outfit to load
constexpr uint64_t kCheckMs = 1500;    // after it is put on: what does it wear?
constexpr uint64_t kHoldMs = 8000;     // after it is put on: let go of the outfit
constexpr uint64_t kAgainMs = 2500;    // after a failure
constexpr int kTries = 3;
constexpr uint64_t kRevealMs = 5000;
enum Do { WAIT_, MAKE, ASK, PUT_ON, CHECK, LET_GO };
struct Dressing {
    enum At : uint8_t { IDLE, LOADING, LOADED, ON, SEEN } at = IDLE;
    uint32_t want = 0, done = 0;  // sums: what it is to wear; what we are finished with (worn, or given up)
    uint64_t since = 0;
    int tries = 0, missing = -1;

    bool busy() const { return at != IDLE; }
    bool verified() const { return at == SEEN && !missing && done == want; }
    bool reveal(uint64_t age) const { return verified() || age >= (want ? kRevealMs : 2500); }
    bool loading() const { return at == LOADING || at == LOADED; }
    // A copy just made, or made again.
    void fresh(uint64_t now) { *this = Dressing{}, since = now + kSettleMs; }
    void wants(uint32_t s) {
        if (want != s) want = s, tries = 0, missing = -1;
    }
    Do next(uint64_t now) const {
        switch (at) {
        case IDLE: return want && want != done && now >= since ? MAKE : WAIT_;
        case LOADING: return now - since > kLoadMs ? LET_GO : ASK;
        case LOADED: return PUT_ON;
        case ON: return now - since >= kCheckMs ? CHECK : WAIT_;
        case SEEN: return now - since >= kHoldMs ? LET_GO : WAIT_;
        }
        return WAIT_;
    }
    void failed(uint64_t now) {
        at = IDLE, since = now + kAgainMs;
        if (++tries >= kTries) done = want;
    }
    void made(bool ok, uint64_t now) {
        if (ok) at = LOADING, since = now;
        else failed(now);
    }
    void loaded() { at = LOADED; }
    void putOn(bool ok, uint64_t now) {
        if (ok) at = ON, since = now;
        else failed(now);
    }
    // `n` pieces missing, -1 if it cannot be told. `s`: the sum that was put on.
    void seen(int n, uint32_t s) {
        at = SEEN;
        bool better = n != 0 && (tries == 0 || (n > 0 && (missing < 0 || n < missing)));
        missing = n;
        if (!better || ++tries >= kTries) done = s;
    }
    void letGo(uint64_t now) {
        if (at == LOADING) return failed(now);  // it never loaded
        at = IDLE, since = now;
    }
};

}  // namespace look
