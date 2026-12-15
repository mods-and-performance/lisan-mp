// VI:MP's client scripts: the client side of FiveM-style resources, run in vimp.asi.
// One Lua 5.4 state per resource, with the FiveM API of server/src/prelude.lua (the same file the
// server runs), natives by FiveM name (natives_fivem.inc), and the network through vimp.cpp.
//
// Everything here runs on the game's script thread (natives need it): vimp.cpp calls in from tick().
#pragma once
#include <map>
#include <cstdint>
#include <string>
#include <vector>

#include "types.h"

namespace scripts {

// What the script host needs from vimp.cpp.
struct Env {
    bool (*emote)(const char*) = nullptr;
    std::vector<uint8_t> (*vehicle)(Entity, const std::vector<uint8_t>*) = nullptr;
    std::vector<uint8_t> (*outfit)(Entity ped, const std::vector<uint8_t>* set) = nullptr;
    // A blob to the server (proto/src/blob.rs kinds), reliably and in order.
    void (*sendBlob)(uint8_t kind, const std::vector<uint8_t>& body) = nullptr;
    void (*log)(const char* line) = nullptr;
    // My server id (-1 before WELCOME).
    int (*myServerId)() = nullptr;
    std::string (*myName)() = nullptr;
    // The other players as the client knows them: server id, name and ped (none: not in range).
    struct Remote {
        int id;
        std::string name;
        Entity ped;
    };
    std::vector<Remote> (*remotes)() = nullptr;

    // Targeting (scripts_target.cpp, docs/RESOURCES.md). The camera, read as the name tags read it:
    // where it is, yaw and pitch in radians (target.h's convention), field of view in degrees and the
    // window's width over height. None: scripts see no camera.
    int (*preview)(uint64_t model, Vector3 pos, float yaw, float* floor) = nullptr;
    void (*camera)(float pos[3], float& yaw, float& pitch, float& fovDeg, float& aspect) = nullptr;
    // What a ray may hit when the game's shape test says nothing, and what a hit entity is: players'
    // copies, our own ped and cars, other players' cars and the crowd's copies.
    struct Target {
        Entity ent;
        int type;      // FiveM's GetEntityType: 1 ped, 2 vehicle, 3 object
        int serverId;  // the player it is or belongs to (-1: the crowd's, no player's)
        int netId;     // its network id on the server (a player's: their server id)
        float pos[3];
        float heading;  // degrees
        float half[3];  // half sizes of its box: across, along, up
    };
    std::vector<Target> (*targets)() = nullptr;
    // Delete a car this game holds (a parked stolen car: lisan-garages). Whether it is gone.
    bool (*deleteVehicle)(Entity car) = nullptr;
};

void init(const Env& env, const std::string& dataDir);
// A whole blob from the server (KIND_FILE, KIND_START, KIND_STOP, KIND_EVENT, KIND_STATE, KIND_CONVAR).
void onBlob(uint8_t kind, const std::vector<uint8_t>& body);
// A line typed in chat: a "/name ..." that a client script registered (RegisterCommand) runs here, as in FiveM,
// and true comes back: it is not sent to the server. Anything else: false.
bool command(const std::string& line);
// Every frame: threads due, key mappings.
void tick();
std::vector<std::string> resourceTimes(bool reset);
/// Local script event from native code (payload: one msgpack value, usually an integer id).
void dispatchLocal(const std::string& name, uint32_t arg);
// The server dropped us or we joined again: stop every resource (the server sends them again).
void reset();
void objectEvent(const char* name, uint32_t id, const Entity& e, const std::string& owner,
                 const std::map<std::string, std::string>& state);
// For the debug overlay: how many resources run, and the last error.
size_t running();
std::string lastError();

}  // namespace scripts
