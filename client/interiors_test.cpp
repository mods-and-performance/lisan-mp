// Offline unit tests for client/interiors.h (JSON catalogue parser, lookup, enter/exit state machine, door locks, /interior command).
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "interiors.h"

namespace {

int g_pass = 0, g_fail = 0;

void check(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

std::string readFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void testRealCatalogue() {
    // Try paths relative to build/client/Release or repo root.
    std::string text = readFile("data/interiors.json");
    if (text.empty()) text = readFile("../../../data/interiors.json");
    if (text.empty()) text = readFile("../../data/interiors.json");
    check(!text.empty(), "located data/interiors.json");

    interiors::Catalogue cat;
    std::string err;
    check(cat.loadJson(text, &err), "parsed data/interiors.json");
    check(cat.schemaVersion == 1, "schema_version == 1");
    check(cat.gameBuild == 1794606036u, "game_build == 1794606036");
    check(cat.entries.size() >= 13, "catalogue has >= 13 entries");

    const auto* gas = cat.find("gas_station_store");
    check(gas != nullptr && gas->canEnter(), "gas_station_store is enterable");
    check(gas && gas->hasDoorPos && gas->kind == "store", "gas_station_store has door + kind=store");
    check(gas && gas->confidence == "recorded_in_game", "gas_station_store confidence is recorded_in_game");
    check(cat.find("gas") == gas, "alias 'gas' resolves to gas_station_store");
    check(cat.find("Gas Station Store") == gas, "display name resolves case-insensitively");

    const auto* heist = cat.find("heist_test_store");
    check(heist != nullptr && heist->canEnter(), "heist_test_store is enterable");
    check(heist && !heist->hasDoorPos && heist->confidence == "partial_recorded", "heist_test_store marked partial_recorded");

    const auto* trailer = cat.find("trailer");
    check(trailer != nullptr && trailer->id == "keys_trailer", "alias 'trailer' resolves to keys_trailer");
    check(trailer && !trailer->canEnter() && trailer->confidence == "unverified", "unverified entries cannot be entered");

    const auto* g1 = cat.find("domestic_timbers_garage");
    const auto* g2 = cat.find("7th_ave");
    check(g1 != nullptr && g1->kind == "garage" && g1->confidence == "unverified", "domestic_timbers_garage present & unverified");
    check(g2 != nullptr && g2->id == "seventh_avenue_garage" && g2->kind == "garage", "7th_ave resolves to seventh_avenue_garage");
}

void testJsonErrorsAndHex() {
    interiors::Catalogue cat;
    std::string err;
    check(!cat.loadJson("{not valid json", &err) && !err.empty(), "rejects malformed JSON");

    const std::string sample = R"({
      "schema_version": 1,
      "game_build": 1794606036,
      "interiors": [{
        "id": "test_home",
        "name": "Test Home",
        "aliases": ["th"],
        "kind": "home",
        "confidence": "verified",
        "door": { "pos": [10.0, 20.0, 3.0], "heading": 1.5, "door_hash": "0x1234ABCD", "model_key": "0x1122334455667788" },
        "interior_spawn": { "pos": [15.0, 22.0, 3.1], "heading": 0.5 },
        "interior_id": 42,
        "interior_name": "v_test_home",
        "interior_hash": "0xCAFEBABE",
        "ipls": ["0x00001234"],
        "entity_sets": ["set_modern"]
      }]
    })";
    err.clear();
    check(cat.loadJson(sample, &err), "parses full verified entry with hex fields");
    const auto* e = cat.find("th");
    check(e != nullptr && e->hasDoorHash && e->doorHash == 0x1234ABCDu, "parses hex door_hash");
    check(e != nullptr && e->hasDoorModelKey && e->doorModelKey == 0x1122334455667788ull, "parses 64-bit hex model_key");
    check(e != nullptr && e->hasInteriorId && e->interiorId == 42, "parses interior_id");
    check(e != nullptr && e->hasInteriorHash && e->interiorHash == 0xCAFEBABEu, "parses interior_hash");
    check(e != nullptr && e->ipls.size() == 1 && e->entitySets.size() == 1, "parses ipls and entity_sets");
}

void testTransitionEnterAndExit() {
    interiors::Entry e;
    e.id = "gas_station_store";
    e.name = "Gas Station Store";
    e.hasDoorPos = true;
    e.doorPos = {-1185.2f, 58.6f, 0.91f};
    e.doorHeading = -1.64f;
    e.hasSpawnPos = true;
    e.spawnPos = {-1177.5f, 58.0f, 1.1f};
    e.spawnHeading = -1.57f;
    e.entitySets = {"set_a"};

    interiors::Transition tr;
    check(!tr.busy(), "starts idle");
    check(tr.beginEnter(e, {-2200.0f, -5900.0f, 2.9f}, 0.0f, 1000), "beginEnter succeeds");
    check(tr.phase == interiors::Phase::FadeOut, "phase is FadeOut");

    // Mid fade-out
    auto c1 = tr.step(1150, {-2200.0f, -5900.0f, 2.9f}, 0, false, true);
    check(c1.fadeAlpha > 100 && c1.fadeAlpha < 200 && !c1.doTeleport, "fade out interpolates alpha");

    // End of fade-out -> TeleportAndPin (long teleport because > 150 m)
    auto c2 = tr.step(1300, {-2200.0f, -5900.0f, 2.9f}, 0, false, false);
    check(c2.fadeAlpha == 255 && c2.freeze && c2.doTeleport && c2.useLongTeleport, "long teleport triggers START_PLAYER_TELEPORT");
    check(tr.phase == interiors::Phase::WaitReady, "advances to WaitReady");

    // Streaming in: interior handle appears -> pin it
    auto c3 = tr.step(1400, e.spawnPos, 77, false, false);
    check(c3.pinInterior && tr.pinnedInterior == 77, "pins discovered interior handle");
    check(!c3.unfreeze && tr.phase == interiors::Phase::WaitReady, "stays black while not ready");

    // Interior ready + collision ready after minHoldBlackMs -> activate entity sets + unfreeze + fade in
    auto c4 = tr.step(1600, e.spawnPos, 77, true, true);
    check(c4.activateSets && c4.unfreeze && c4.clearFocus && c4.doTeleport && !c4.timedOut, "activates sets, places cleanly, unfreezes");
    check(tr.inside && tr.phase == interiors::Phase::FadeIn, "marks inside and starts FadeIn");

    // Fade in completes
    auto c5 = tr.step(1950, e.spawnPos, 77, true, true);
    check(c5.finished && c5.fadeAlpha == 0 && !tr.busy(), "enter transition finishes cleanly");

    // Now exit -> should go to doorPos and unpin interior 77
    check(tr.beginExit(e.spawnPos, 2000), "beginExit succeeds");
    auto x1 = tr.step(2300, e.spawnPos, 77, true, true);
    check(x1.freeze && x1.doTeleport && !x1.useLongTeleport && x1.unpinInterior && x1.unpinId == 77 && x1.clearRoom,
          "exit unpins interior, clears room, short-teleports to door");
    check(tr.pinnedInterior == 0, "pinnedInterior cleared on exit");

    auto x2 = tr.step(2600, e.doorPos, 0, false, true);
    check(x2.unfreeze && !tr.inside && tr.phase == interiors::Phase::FadeIn, "exit unfreezes and clears inside");
    auto x3 = tr.step(2950, e.doorPos, 0, false, true);
    check(x3.finished && !tr.busy(), "exit finishes cleanly");
}

void testTimeoutFallback() {
    interiors::Entry e;
    e.id = "slow_int";
    e.hasSpawnPos = true;
    e.spawnPos = {10.0f, 10.0f, 5.0f};
    interiors::Transition tr;
    tr.beginEnter(e, {0.0f, 0.0f, 5.0f}, 0.0f, 0);
    tr.step(300, {0.0f, 0.0f, 5.0f}, 0, false, false);
    // Collision never loads -> must unfreeze on timeout instead of hanging on black screen forever!
    auto c = tr.step(4500, {10.0f, 10.0f, 5.0f}, 99, false, false);
    check(c.timedOut && c.unfreeze && tr.phase == interiors::Phase::FadeIn, "wait-ready timeout unfreezes and fades in");
}

void testCommandsAndDoors() {
    auto p1 = interiors::parseCommand("/interior gas_station_store");
    check(p1.kind == interiors::CmdKind::Enter && p1.arg == "gas_station_store", "parse /interior <name>");
    auto p2 = interiors::parseCommand("/interior exit");
    check(p2.kind == interiors::CmdKind::Exit, "parse /interior exit");
    auto p3 = interiors::parseCommand("/interior list");
    check(p3.kind == interiors::CmdKind::List, "parse /interior list");
    auto p4 = interiors::parseCommand("/interior probe");
    check(p4.kind == interiors::CmdKind::Probe, "parse /interior probe");
    auto p5 = interiors::parseCommand("/interior lock gas");
    check(p5.kind == interiors::CmdKind::Lock && p5.arg == "gas", "parse /interior lock");
    auto p6 = interiors::parseCommand("/interior unlock gas");
    check(p6.kind == interiors::CmdKind::Unlock && p6.arg == "gas", "parse /interior unlock");
    auto p7 = interiors::parseCommand("/interiorsomething");
    check(p7.kind == interiors::CmdKind::None, "does not match unrelated slash command");

    interiors::DoorBook db;
    check(!db.isLocked("gas_station_store"), "door initially unlocked");
    db.setLocked("gas_station_store", true, 100);
    check(db.isLocked("gas_station_store"), "door locked");
    db.setLocked("gas_station_store", false, 200);
    check(!db.isLocked("gas_station_store"), "door unlocked");
}

void testPlacesSchemaTemplatesAndWire() {
    const std::string placesJson = R"({
      "schema_version": 1,
      "game_build": 1794606036,
      "heading_units": "radians",
      "places": [
        {
          "id": "bayside_apartment",
          "name": "Bayside Apartment",
          "kind": "home",
          "confidence": "verified",
          "door": null,
          "interior_spawn": { "pos": [100.0, 200.0, 15.0], "heading": 1.5 },
          "exit_door": { "pos": [98.0, 200.0, 15.0], "heading": -1.5 },
          "interior_id": 55,
          "interior_hash": "0xABCD1234",
          "interior_origin": [101.0, 201.0, 15.0]
        },
        {
          "id": "bayside_204",
          "name": "Bayside Apt 204",
          "kind": "home",
          "interior": "bayside_apartment",
          "price": 260000,
          "door": [50.0, 60.0, 5.0, 0.75]
        }
      ]
    })";
    interiors::Catalogue cat;
    std::string err;
    check(cat.loadJson(placesJson, &err), "parses server places.json format");
    const auto* unit = cat.find("bayside_204");
    check(unit != nullptr && unit->hasDoorPos && unit->hasPrice && unit->price == 260000, "parses shorthand door array and price");
    check(unit && !unit->hasSpawnPos && unit->interiorTemplate == "bayside_apartment", "unit references interior template");

    interiors::Entry resolved = cat.resolve(*unit);
    check(resolved.canEnter() && resolved.spawnPos.x == 100.0f && resolved.hasExitDoorPos && resolved.exitDoorPos.x == 98.0f,
          "resolve() inherits interior_spawn and exit_door from template");
    check(resolved.hasInteriorId && resolved.interiorId == 55 && resolved.hasInteriorHash && resolved.interiorHash == 0xABCD1234u,
          "resolve() inherits interior_id and interior_hash from template");

    check(interiors::isPlaceCommand("/place new cafe public"), "matches /place new");
    check(interiors::isPlaceCommand("  /PLACE door "), "matches /PLACE case-insensitively");
    check(interiors::isPlaceCommand("/place"), "matches bare /place");
    check(!interiors::isPlaceCommand("/placement test"), "does not match unrelated /placement");

    interiors::ProbeSnapshot snap;
    snap.hasPose = true;
    snap.pos = {1.5f, -2.5f, 3.25f};
    snap.heading = 1.57f;
    snap.hasInteriorId = true;
    snap.interiorId = 77;
    snap.hasInteriorHash = true;
    snap.interiorHash = 0xCAFEBABEu;
    snap.hasInteriorOrigin = true;
    snap.interiorOrigin = {10.0f, 20.0f, 3.0f};
    auto encoded = interiors::encodePlaceCmd("/place inside", snap);
    check(encoded.size() == 40 + 13 && encoded[0] == interiors::PLACE_MSG_CMD && encoded[1] == 0x0Fu,
          "encodePlaceCmd sets opcode, flags, and exact byte length");

    std::vector<uint8_t> syncBody;
    syncBody.push_back(interiors::PLACE_MSG_SYNC);
    syncBody.insert(syncBody.end(), placesJson.begin(), placesJson.end());
    std::string outJson;
    check(interiors::decodePlaceSync(syncBody, outJson) && outJson == placesJson, "decodePlaceSync round-trips JSON");

    std::vector<uint8_t> enterBody = {interiors::PLACE_MSG_ENTER, 4, 0, 'c', 'a', 'f', 'e'};
    std::string enterId;
    check(interiors::decodePlaceEnter(enterBody, enterId) && enterId == "cafe", "decodePlaceEnter reads id");
    check(interiors::isPlaceExit({interiors::PLACE_MSG_EXIT}), "isPlaceExit recognizes exit msg");
}

}  // namespace

int main() {
    testRealCatalogue();
    testJsonErrorsAndHex();
    testTransitionEnterAndExit();
    testTimeoutFallback();
    testCommandsAndDoors();
    testPlacesSchemaTemplatesAndWire();
    std::printf("interiors_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
