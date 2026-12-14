// The same clothes and the same paint in every game (docs/CROWD.md): read from the real person or car, sent as nodes
// (look.h), put on the copies. `same_look=0` in vimp.ini turns it off. Log lines start "look:".
//
// What the game has for this (which commands make, fill, load and put on an outfit, and where a car's number for its
// look is) was found by ReVIved-MP, viper, gecko-vimp and VI-MP: THIRD_PARTY.md. The code here is ours.
//
// Included by vimp.cpp inside its anonymous namespace, before crowd.h.
#pragma once

namespace clothes {

using look::Clothes;
using look::Paint;

// The game's functions used here, each checked by its first bytes before it is ever called.
struct Fn { uint32_t rva; uint8_t head[12]; const char* what; };
constexpr Fn kPedClothes{0x50A16E0, {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00}, "a person's clothes"};
constexpr Fn kCarLook{0x4E68150, {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x04, 0x00}, "a car's look"};
constexpr Fn kLoad{0x27993D0, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00}, "loading an outfit"};
constexpr Fn kLock{0x4B40, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28}, "locking the outfits"};
constexpr Fn kUnlock{0x4D9DAB0, {0x48, 0x8B, 0x01, 0xFF, 0x49, 0x10, 0x75, 0x2A, 0x49, 0xB8, 0x00, 0x00}, "unlocking them"};
constexpr Fn kOutfit{0x2772490, {0x0F, 0xB7, 0xC1, 0x3B, 0x05, 0x3B, 0x10, 0x13, 0x05, 0x73, 0x21, 0xC1}, "an outfit's record"};
constexpr Fn kOwner{0x3E49960, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xD6, 0x89, 0xCA, 0x44}, "whose body a piece is for"};
constexpr Fn kAllow{0x2776A40, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48}, "letting a body wear it"};
constexpr Fn kCarMods{0x4ABBAB7, {0x8B, 0x88, 0x04, 0x03, 0x00, 0x00, 0x48, 0x8B, 0x90, 0x08, 0x03, 0x00}, "a car's fitted parts"};
constexpr uint32_t kOutfitsLock = 0x7895AB8, kCarPreset = 0x2E4, kCarModCount = 0x304, kCarModItems = 0x308, kCount = 76, kPieces = 80;
enum : uint64_t {
    N_NEW = 0xF3C87E2F9F2FF6B1ull, N_FREE = 0x8D7FC24751107432ull, N_WORN = 0xB50C7619AE6B8700ull,
    N_ADD = 0x702229C7017811F7ull, N_TICKET = 0xAFA09F8BEEEE7FB7ull, N_LOADED = 0xFCB8DFE9665755DBull,
    N_PUT_ON = 0x33E80177B03DA5B6ull, N_BODY = 0xC4A66B60B1AB2291ull, N_SLOT = 0xDD880D8F2B9452E2ull,
    N_PRESET = 0x6641A3E95C5A9BCFull, N_PART = 0x5F92584040AFFA8Full, N_FIT = 0xF8D9720AB9633C40ull,
    N_UNFIT = 0xBAF45734DD937C4Eull,
};
constexpr uint32_t kColour1 = 0xFDB508CBu, kColour2 = 0x96853611u;
constexpr int kAtOnce = 1;  // one outfit loading at a time to avoid streaming hitches

uintptr_t g_base = 0;
bool g_people = false, g_cars = false;
bool g_colours = false;       // primary/secondary paint items synced
bool g_colourNative = false;  // N_PART native exists in this build
bool g_colourMem = false;     // fitted parts array at comp+0x304/0x308 verified in this build

bool there(const Fn& f) {
    __try { return !std::memcmp(reinterpret_cast<const void*>(g_base + f.rva), f.head, sizeof f.head); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void start() {
    static bool done = false;
    if (done) return;
    done = true;
    if (iniString("same_look", "1") == "0") return logf("look: off (same_look=0)");
    g_base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!g_base) return logf("look: off: no game image");
    g_people = g_cars = true;
    for (const Fn* f : {&kPedClothes, &kLoad, &kLock, &kUnlock, &kOutfit, &kOwner, &kAllow})
        if (!there(*f)) g_people = false, logf("look: no clothes: %s is not where it was in build 1.0.2.1", f->what);
    for (uint64_t n : {N_NEW, N_FREE, N_WORN, N_ADD, N_TICKET, N_LOADED, N_PUT_ON, N_BODY, N_SLOT})
        if (!nativeExists(n)) g_people = false, logf("look: no clothes: command 0x%016llX is not in this game", (unsigned long long)n);
    if (!there(kCarLook)) g_cars = false, logf("look: no paint: %s is not where it was in build 1.0.2.1", kCarLook.what);
    if (!nativeExists(N_PRESET)) g_cars = false, logf("look: no paint: command 0x%016llX is not in this game", (unsigned long long)N_PRESET);
    g_colourNative = g_cars && nativeExists(N_PART);
    g_colourMem = g_cars && there(kCarMods);
    g_colours = g_cars && nativeExists(N_FIT) && nativeExists(N_UNFIT) && (g_colourNative || g_colourMem);
    logf("look: clothes %s, paint %s (colours %s)", g_people ? "on" : "off", g_cars ? "on" : "off",
         !g_colours ? "no" : g_colourNative ? "native" : "direct");
}

// Every call into the game guarded: what fails says so and changes nothing. `T` what comes back, `other` if it fails.
template <class F, class T> T safe(F f, T other) {
    __try { return f(); } __except (EXCEPTION_EXECUTE_HANDLER) { return other; }
}
uint64_t partOf(const Fn& f, Entity e, uint32_t sort) {
    uintptr_t p = resolveEntity(&e);
    uint32_t id = 0;
    if (!p || !readU32(p + 0x9C, id) || (id & 0x3E0000) != sort) return 0;
    return safe([&] { return reinterpret_cast<uint64_t (*)(uint32_t)>(g_base + f.rva)(id); }, uint64_t(0));
}
bool dressable(Ped p) { return g_people && partOf(kPedClothes, p, 0x60000) != 0; }

// ---- clothes --------------------------------------------------------------------------------------------------------
struct Cells { uint64_t a, b; };
bool good(uint32_t outfit) { return (outfit & 0xFFFF) != 0xFFFF; }
uint32_t newOutfit() { return safe([] { return vh::invoke<uint32_t>(N_NEW); }, 0xFFFFFFFFu); }
void freeOutfit(uint32_t o) { safe([&] { return vh::invoke<void>(N_FREE, o), 0; }, 0); }
bool lock(const Fn& f) {
    return safe([&] { return reinterpret_cast<void (*)(uintptr_t)>(g_base + f.rva)(g_base + kOutfitsLock), true; }, false);
}

// What `p` wears, as the game writes it into an outfit made for it. False: it cannot be told (now).
bool worn(Ped p, Clothes& out) {
    out.clear();
    if (!dressable(p)) return false;
    uint32_t o = newOutfit();
    if (!good(o)) return false;
    bool ok = safe([&] { return vh::invoke<bool>(N_WORN, p, o); }, false);
    if (ok && lock(kLock)) {
        uint64_t rec = safe([&] { return reinterpret_cast<uint64_t (*)(uint32_t)>(g_base + kOutfit.rva)(o); }, uint64_t(0)), at = 0;
        uint32_t n = 0;
        ok = rec > 0x10000 && readU32(rec + kCount, n) && readU64(rec + kPieces, at) && n && n < 256 && plausiblePtr(at);
        for (uint32_t i = 0; ok && i < n; ++i) {
            look::Piece piece;
            ok = readU32(at + 8ull * i, piece.item) && readU32(at + 8ull * i + 4, piece.variant);
            out.push_back(piece);
        }
        lock(kUnlock);
    } else {
        ok = false;
    }
    freeOutfit(o);
    if (out.size() > look::kMost) out.resize(look::kMost);
    return ok;
}

// Some pieces are made for one person's body, and the game only lets the bodies on a list of its own wear them.
void allow(const Clothes& c) {
    static std::unordered_set<uint64_t> seen;
    Clothes fresh;
    for (auto& p : c)
        if (!seen.count(p.key())) fresh.push_back(p);
    // Marked seen only once the lock is had: a busy lock must not leave these pieces unallowed for good.
    if (fresh.empty() || !lock(kLock)) return;
    for (auto& p : fresh) seen.insert(p.key());
    for (auto& p : fresh) {
        uint64_t rec = safe([&] { return reinterpret_cast<uint64_t (*)(uint32_t, uint32_t, uint32_t)>(g_base + kOwner.rva)(p.item, p.variant, 0); }, uint64_t(0));
        uint64_t body = 0;
        if (rec < 0x10000 || rec > 0x7FFFFFFFFFFFull || !readU64(rec + 8, body) || !body) continue;
        safe([&] { return reinterpret_cast<void (*)(uint64_t)>(g_base + kAllow.rva)(body), 0; }, 0);
    }
    lock(kUnlock);
}

// An outfit of the copy's own body and these clothes, loading. 0xFFFFFFFF: not possible (now).
uint32_t make(Ped p, const Clothes& c, Clothes& put) {
    put.clear();
    uint32_t o = newOutfit();
    if (!good(o)) return 0xFFFFFFFFu;
    bool ok = safe([&] { return vh::invoke<bool>(N_BODY, p, o); }, false);
    if (ok) {
        for (auto& piece : c)
            if (safe([&] { return vh::invoke<uint32_t>(N_SLOT, piece.item); }, 0u)) put.push_back(piece);
        ok = !put.empty();  // an outfit with nothing in it would undress them
    }
    if (ok) {
        allow(put);
        for (auto& piece : put) safe([&] { return vh::invoke<bool>(N_ADD, o, piece.key()); }, false);
        alignas(16) uint64_t none[2][4] = {};
        ok = safe([&] {
            return reinterpret_cast<bool (*)(uint32_t, int32_t, const uint64_t*, const uint64_t*)>(g_base + kLoad.rva)(o, 6, none[0], none[1]);
        }, false);
    }
    if (ok) return o;
    freeOutfit(o);
    return 0xFFFFFFFFu;
}
bool ticket(uint32_t o, Cells& t) {
    t = safe([&] { return vh::invoke<Cells>(N_TICKET, o); }, Cells{});
    t.b &= 0xFFFFFFFFull;
    return t.a || t.b;
}
bool isLoaded(uint32_t o) {
    Cells t;
    return ticket(o, t) && safe([&] { return vh::invoke<bool>(N_LOADED, t.a, t.b); }, false);
}
bool putOn(Ped p, uint32_t o) {
    Cells t;
    return ticket(o, t) && safe([&] { return vh::invoke<bool>(N_PUT_ON, p, t.a, t.b, false); }, false);
}

// ---- paint ----------------------------------------------------------------------------------------------------------
uint32_t colour(Vehicle v, uint32_t slot) {
    uint32_t r = safe([&] { return vh::invoke<uint32_t>(N_PART, v, static_cast<uint64_t>(slot)); }, 0u);
    return r == slot || r == 0xFFFFFFFFu ? 0 : r;  // an empty slot answers with itself
}
// Reads preset and primary/secondary colour items directly from the vehicle appearance component (build 1.0.2.1
// layout verified via kCarMods: comp+0x304 count, comp+0x308 ItemRecord**, rec+0x10->+0x0C slot hash, rec+0x20 item hash).
// Returns true whenever the appearance component is readable (even if preset and colours are 0).
bool readCarLook(Vehicle v, Paint& out, bool logDiag, std::map<uint32_t,uint32_t>* parts = nullptr) {
    out = Paint{};
    if (!g_cars) return false;
    uint64_t rec = partOf(kCarLook, v, 0x40000);
    if (rec < 0x10000 || !readU32(rec + kCarPreset, out.preset)) return false;
    if (g_colourNative) {
        out.first = colour(v, kColour1);
        out.second = colour(v, kColour2);
    }
    if (g_colourMem && (parts || !g_colourNative)) {
        uint32_t n = 0;
        uint64_t at = 0;
        if (readU32(rec + kCarModCount, n) && n > 0 && n < 256 && readU64(rec + kCarModItems, at) && plausiblePtr(at)) {
            for (uint32_t i = 0; i < n; ++i) {
                uint64_t itemRec = 0, meta = 0;
                uint32_t slot = 0, item = 0;
                if (!readU64(at + 8ull * i, itemRec) || !plausiblePtr(itemRec)) continue;
                if (!readU64(itemRec + 0x10, meta) || !plausiblePtr(meta)) continue;
                if (!readU32(meta + 0x0C, slot) || !readU32(itemRec + 0x20, item) || !item) continue;
                if (slot == kColour1) out.first = item;
                else if (slot == kColour2) out.second = item;
                else if (parts && slot && slot != item) (*parts)[slot] = item;
            }
            if (logDiag && !out.known()) {
                static int diagCount = 0;
                if (diagCount < 5) {
                    ++diagCount;
                    std::string sample;
                    for (uint32_t i = 0; i < n && i < 6; ++i) {
                        uint64_t itemRec = 0, meta = 0;
                        uint32_t slot = 0, item = 0;
                        if (!readU64(at + 8ull * i, itemRec) || !plausiblePtr(itemRec)) continue;
                        if (!readU64(itemRec + 0x10, meta) || !plausiblePtr(meta)) continue;
                        readU32(meta + 0x0C, slot);
                        readU32(itemRec + 0x20, item);
                        char buf[32];
                        snprintf(buf, sizeof buf, " %08X:%08X", slot, item);
                        sample += buf;
                    }
                    logf("look: car diag (no preset/colour1/2): %u fitted parts:%s", n, sample.c_str());
                }
            }
        }
    }
    return true;
}
bool painted(Vehicle v, Paint& out) {
    return readCarLook(v, out, true) && out.known();
}
void repaint(Vehicle v, const Paint& is, const Paint& want) {
    if (want.preset && want.preset != is.preset) {
        safe([&] { return vh::invoke<void>(N_PRESET, v, want.preset), 0; }, 0);
        return;  // it may bring the colours with it: looked at again next time
    }
    if (!g_colours) return;
    auto one = [&](uint32_t now, uint32_t then) {
        if (!then || now == then) return;
        if (now) safe([&] { return vh::invoke<void>(N_UNFIT, v, static_cast<uint64_t>(now)), 0; }, 0);
        safe([&] { return vh::invoke<void>(N_FIT, v, static_cast<uint64_t>(then)), 0; }, 0);
    };
    one(is.first, want.first), one(is.second, want.second);
}

// ---- the copies -----------------------------------------------------------------------------------------------------
struct Tally { int dressed = 0, partly = 0, failed = 0, painted = 0, notPainted = 0; } g_tally;

bool onNode(Remote& rm, uint8_t node, const std::vector<uint8_t>& d) {
    if (node == look::NODE_PAINT) {
        Paint p;
        if (look::read(d, p) && !(p == rm.paint)) rm.paint = p, rm.paintTries = 0, rm.paintAt = 0;
        return true;
    }
    if (node < look::NODE_CLOTHES || node >= look::NODE_CLOTHES + look::kNodes) return false;
    if (!rm.hasOutfit && rm.clothesIn.take(node, d, rm.clothes)) rm.dressing.wants(look::sum(rm.clothes));
    return true;
}

// A copy goes away, or its clothes are not ours to change any more.
void forget(Remote& rm) {
    if (rm.outfit != 0xFFFFFFFFu) freeOutfit(rm.outfit);
    rm.outfit = 0xFFFFFFFFu;
    rm.dressing = look::Dressing{};
    rm.lookFor = {};
    rm.hiddenForLook = 0;
}

void beginLook(Remote& rm, uint64_t now) {
    start();
    forget(rm);
    rm.stall = {};
    rm.lookFor = rm.ped;
    rm.dressing.fresh(now);
    if (!rm.clothes.empty()) rm.dressing.wants(look::sum(rm.clothes));
    // Even a late outfit must not expose a bare copy during initial streaming.
    if (g_people && rm.model == rm.spawnedModel) rm.hiddenForLook = now;
    ENTITY::SET_ENTITY_VISIBLE(rm.ped, !rm.hiddenForLook && !rm.hiddenNoCar);
    ENTITY::SET_ENTITY_ALPHA(rm.ped, 255, FALSE);
}

void reveal(uint16_t id, Remote& rm, uint64_t now) {
    if (!rm.hiddenForLook || now < rm.hiddenForLook) return;
    const auto& g = rm.dressing;
    if (!g.reveal(now - rm.hiddenForLook)) return;
    if (!g.verified()) logf("look: %u model %016llX visible after timeout, missing %d, usable %zu of %zu", id,
                       (unsigned long long)rm.model, g.missing, rm.clothesPut.size(), rm.clothes.size());
    rm.hiddenForLook = 0;
    if (!rm.hiddenNoCar && ENTITY::DOES_ENTITY_EXIST(rm.ped)) ENTITY::SET_ENTITY_VISIBLE(rm.ped, TRUE);
}
void dress(uint16_t id, Remote& rm, uint64_t now, int& loading) {
    if (!(rm.lookFor == rm.ped)) beginLook(rm, now);
    auto& g = rm.dressing;
    look::Do what = g.next(now);
    if (what == look::WAIT_ || rm.spawnedModel != rm.model) return;
    if (what != look::LET_GO && !dressable(rm.ped)) return;
    const bool player = !rm.crowd;
    switch (what) {
    case look::MAKE:
        if (loading >= kAtOnce) return;
        rm.outfit = make(rm.ped, rm.clothes, rm.clothesPut);
        rm.clothesSum = g.want;
        g.made(good(rm.outfit), now);
        loading += good(rm.outfit);
        if (!good(rm.outfit) && g.done == g.want) {
            ++g_tally.failed;
            if (player) logf("look: %s (%u): their clothes could not be made here", rm.name.c_str(), id);
        }
        break;
    case look::ASK:
        if (isLoaded(rm.outfit)) g.loaded();
        break;
    case look::PUT_ON: {
        bool ok = putOn(rm.ped, rm.outfit);
        if (!ok) freeOutfit(rm.outfit), rm.outfit = 0xFFFFFFFFu, ++g_tally.failed;
        g.putOn(ok, now);
        if (player) logf("look: %s (%u): %zu pieces put on%s", rm.name.c_str(), id, rm.clothesPut.size(), ok ? "" : ": REFUSED");
        break;
    }
    case look::CHECK: {
        Clothes has;
        bool read = worn(rm.ped, has);
        int miss = read ? look::lacks(rm.clothesPut, has) : -1;
        g.seen(miss, rm.clothesSum);
        if (g.done == rm.clothesSum && (miss || rm.clothesPut.size() < rm.clothes.size())) {
            std::string missing;
            for (const auto& piece : rm.clothes) {
                if (std::find(has.begin(), has.end(), piece) != has.end()) continue;
                char key[22];
                snprintf(key, sizeof key, " %08X:%08X", piece.item, piece.variant);
                missing += key;
            }
            logf("look: %u model %016llX missing%s", id, (unsigned long long)rm.model, read ? missing.c_str() : " unknown");
        }
        if (g.done == rm.clothesSum) ++(miss == 0 ? g_tally.dressed : g_tally.partly);
        static int said = 0;
        if (player || said++ < 30)
            logf("look: %s %u wears %d of %zu pieces (sent %zu)", player ? rm.name.c_str() : "person", id,
                 miss < 0 ? -1 : static_cast<int>(rm.clothesPut.size()) - miss, rm.clothesPut.size(), rm.clothes.size());
        break;
    }
    case look::LET_GO:
        if (g.at == look::Dressing::LOADING) ++g_tally.failed;
        if (good(rm.outfit)) freeOutfit(rm.outfit);
        rm.outfit = 0xFFFFFFFFu;
        g.letGo(now);
        break;
    default: break;
    }
}
void paint(uint16_t id, Remote& rm, uint64_t now) {
    if (!(rm.lookFor == rm.ped)) rm.lookFor = rm.ped, rm.paintTries = 0, rm.paintAt = now + 500;
    if (!rm.paint.known() || rm.paintTries < 0 || now < rm.paintAt || rm.spawnedModel != rm.model) return;
    Paint is;
    if (!readCarLook(rm.ped, is, false)) return void(rm.paintAt = now + 1000);
    bool same = (!rm.paint.preset || is.preset == rm.paint.preset) &&
                (!g_colours || ((!rm.paint.first || is.first == rm.paint.first) && (!rm.paint.second || is.second == rm.paint.second)));
    if (same || rm.paintTries >= 4) {
        ++(same ? g_tally.painted : g_tally.notPainted);
        static int said = 0;
        if (!rm.crowd || said++ < 30)
            logf("look: car %u %s: %08X %08X %08X, wanted %08X %08X %08X (%d tries)", id, same ? "as its own" : "NOT as its own", is.preset, is.first,
                 is.second, rm.paint.preset, rm.paint.first, rm.paint.second, rm.paintTries);
        rm.paintTries = -1;
        return;
    }
    ++rm.paintTries;
    rm.paintAt = now + 700;
    repaint(rm.ped, is, rm.paint);
}

// ---- every frame ----------------------------------------------------------------------------------------------------
Clothes g_mine;
uint32_t g_mineSum = 0, g_sentSum = 0;
#include "outfits.h"

void step(Ped me, uint64_t now) {
    start();
    if (!me.valid()) return;
    int loading = 0;
    for (auto& [id, rm] : g_remotes) loading += rm.dressing.loading();
    if (g_people) stepSelf(me, now, loading);
    // Read every two seconds, confirming a change after half a second.
    static uint64_t next = 0;
    if (g_people && !restoring() && now >= next) {
        next = now + 2000;
        Clothes c;
        if (worn(me, c)) {
            publish(c);
            if (changes.previous != changes.published) next = now + 500;
        } else c.clear();
        if (!c.empty() && look::sum(c) != g_mineSum) {
            g_mine = c, g_mineSum = look::sum(c);
            logf("look: we wear %zu pieces", c.size());
        }
        if (g_mineSum && g_myId >= 0 && g_sentSum != g_mineSum) {
            g_sentSum = g_mineSum;
            auto nodes = look::pack(g_mine);
            for (size_t i = 0; i < nodes.size(); ++i) pushNode(static_cast<uint16_t>(g_myId), static_cast<uint8_t>(look::NODE_CLOTHES + i), nodes[i]);
        }
        auto m = g_remotes.find(kMirrorId);
        if (m != g_remotes.end() && g_mineSum) m->second.clothes = g_mine, m->second.dressing.wants(g_mineSum);
    }
    for (auto& [id, rm] : g_remotes) {
        if (!rm.spawned || rm.left) continue;
        if (rm.kind == ENTITY_VEHICLE) {
            if (g_cars) paint(id, rm, now);
        } else if (g_people) {
            dress(id, rm, now, loading);
            reveal(id, rm, now);
        }
    }
    static uint64_t sayAt = 0;
    static Tally said;
    if (now - sayAt >= 10000) {
        sayAt = now;
        if (std::memcmp(&said, &g_tally, sizeof said)) {
            said = g_tally;
            logf("look: copies dressed %d, partly %d, not %d; cars painted %d, not %d; %d loading", said.dressed, said.partly, said.failed, said.painted,
                 said.notPainted, loading);
        }
    }
}

}  // namespace clothes
