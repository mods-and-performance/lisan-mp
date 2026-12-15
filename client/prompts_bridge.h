#pragma once

#include <cstdint>
#include <string>

struct lua_State;

namespace prompts_bridge {

struct Spec {
    uint32_t id = 0;
    float at[3] = {};
    float radius = 1.5f;
    uint32_t bucket = 0;
    uint16_t holdMs = 600;
    bool marker = true;
    bool blip = false;
    bool serverOwned = false;  // validated completion goes to the server
    std::string label;
    std::string event;
    std::string clientEvent;
};

using AddFn = uint32_t (*)(const Spec&);
using RemoveFn = bool (*)(uint32_t);

void set(AddFn add, RemoveFn remove);

uint32_t addFromLua(lua_State* L, int idx);
bool removeId(uint32_t id);

}  // namespace prompts_bridge