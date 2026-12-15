#include "prompts_bridge.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace prompts_bridge {

static AddFn g_add = nullptr;
static RemoveFn g_remove = nullptr;

void set(AddFn add, RemoveFn remove) {
    g_add = add;
    g_remove = remove;
}

static float tableFloat(lua_State* L, int t, const char* k, float def) {
    lua_getfield(L, t, k);
    bool is = lua_isnumber(L, -1);
    float v = is ? static_cast<float>(lua_tonumber(L, -1)) : def;
    lua_pop(L, 1);
    return v;
}

static bool tableBool(lua_State* L, int t, const char* k, bool def) {
    lua_getfield(L, t, k);
    bool v = lua_isboolean(L, -1) ? lua_toboolean(L, -1) != 0 : def;
    lua_pop(L, 1);
    return v;
}

static std::string tableStr(lua_State* L, int t, const char* k, const char* def) {
    lua_getfield(L, t, k);
    const char* v = lua_isstring(L, -1) ? lua_tostring(L, -1) : def;
    std::string out = v ? v : "";
    lua_pop(L, 1);
    return out;
}

uint32_t addFromLua(lua_State* L, int idx) {
    if (!g_add || !lua_istable(L, idx)) return 0;
    Spec s;
    lua_getfield(L, idx, "coords");
    if (!lua_istable(L, -1)) lua_getfield(L, idx, "position");
    int pos = lua_gettop(L);
    if (lua_istable(L, pos)) {
        lua_rawgeti(L, pos, 1);
        lua_rawgeti(L, pos, 2);
        lua_rawgeti(L, pos, 3);
        s.at[0] = static_cast<float>(lua_tonumber(L, -3));
        s.at[1] = static_cast<float>(lua_tonumber(L, -2));
        s.at[2] = static_cast<float>(lua_tonumber(L, -1));
        lua_pop(L, 3);
    }
    lua_pop(L, 1);
    s.at[0] = tableFloat(L, idx, "x", s.at[0]);
    s.at[1] = tableFloat(L, idx, "y", s.at[1]);
    s.at[2] = tableFloat(L, idx, "z", s.at[2]);
    s.radius = tableFloat(L, idx, "radius", s.radius);
    s.bucket = static_cast<uint32_t>(tableFloat(L, idx, "bucket", static_cast<float>(s.bucket)));
    float hold = tableFloat(L, idx, "hold", 0.6f);
    if (hold < 0.05f) hold = 0.05f;
    s.holdMs = static_cast<uint16_t>(hold * 1000.f);
    s.marker = tableBool(L, idx, "marker", s.marker);
    s.blip = tableBool(L, idx, "blip", s.blip);
    s.label = tableStr(L, idx, "label", "Interact");
    s.event = tableStr(L, idx, "event", "");
    s.clientEvent = tableStr(L, idx, "clientEvent", "");
    return g_add(s);
}

bool removeId(uint32_t id) { return g_remove && g_remove(id); }

}  // namespace prompts_bridge