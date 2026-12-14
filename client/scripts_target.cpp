// Targeting for the client scripts (see scripts.h, docs/RESOURCES.md): what a FiveM-style target
// script (ox_target, qtarget, a "look at a player, open a menu" script) needs, under FiveM's names:
//
//   GetScreenCoordFromWorldCoord / World3dToScreen2d   the name tags' projection (target.h)
//   GetGameplayCamCoord / GetGameplayCamRot / ...Fov  the camera as the name tags read it
//   StartShapeTestLosProbe (+ Expensive, Ray), GetShapeTestResult
//   GetEntityType, NetworkGetNetworkIdFromEntity, NetworkGetEntityFromNetworkId, NetworkGetPlayerIndexFromPed,
//   IsPedAPlayer, and VI:MP's own GetEntityServerId and RaycastGameplayCamera.
//
// A ray asks the game first (START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE, then
// GET_SHAPE_TEST_RESULT) and also tries its own ray against the entities VI:MP knows (players'
// copies, our ped and cars, other players' cars, the crowd: scripts::Env::targets) as boxes; the
// nearer hit wins, and the result says which answered ("game" or "vimp").
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>
#include <string>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lgrit_lib.h"
}

#include "main.h"
#include "natives.h"
#include "scripts.h"
#include "target.h"

namespace scripts {

int entityHandle(const Entity& e);          // scripts.cpp
Entity entityFromHandle(lua_Integer h);     // scripts.cpp
const Env& env();                           // scripts.cpp

namespace {

// The game's ray, if it answers: distance along the ray, where, the face's normal and what it hit.
bool gameRay(target::V3 a, target::V3 b, int flags, const Entity& ignore, float& t, target::V3& at, target::V3& n, Entity& hitEnt) {
    Vector3 from{a.x, a.y, a.z}, to{b.x, b.y, b.z};
    int h = vh::invoke<int>(0x5CE1AA79C886F927ull, from, to, flags, ignore, 7);  // START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE
    if (!h) return false;
    alignas(16) uint8_t hit[32] = {}, end[32] = {}, normal[32] = {}, ent[32] = {};
    int st = static_cast<int>(vh::invoke<uint64_t>(0xAEF704E212175383ull, h, (uint64_t)(uintptr_t)hit, (uint64_t)(uintptr_t)end,
                                                   (uint64_t)(uintptr_t)normal, (uint64_t)(uintptr_t)ent, 0ull));  // GET_SHAPE_TEST_RESULT
    if (st == 1 || !hit[0]) return false;  // 1: not done (a synchronous one should be); no hit
    float e[3], nn[3];
    std::memcpy(e, end, 12);
    std::memcpy(nn, normal, 12);
    if (!std::isfinite(e[0]) || !std::isfinite(e[1]) || !std::isfinite(e[2])) return false;
    at = {e[0], e[1], e[2]};
    n = {nn[0], nn[1], nn[2]};
    t = target::len(at - a);
    std::memcpy(&hitEnt, ent, sizeof hitEnt);
    return true;
}

const Env::Target* findTarget(const std::vector<Env::Target>& ts, const Entity& e) {
    if (!e.valid()) return nullptr;
    for (auto& t : ts)
        if (t.ent == e) return &t;
    return nullptr;
}

// __vimp_target.cam() -> x, y, z, yaw, pitch (radians), fov (degrees), aspect; nil without a camera.
int t_cam(lua_State* L) {
    if (!env().camera) return 0;
    float p[3], yaw, pitch, fov, aspect;
    env().camera(p, yaw, pitch, fov, aspect);
    for (float v : {p[0], p[1], p[2], yaw, pitch, fov, aspect}) lua_pushnumber(L, v);
    return 7;
}

// __vimp_target.screen(x, y, z) -> on screen, sx, sy (0..1; -1, -1 behind the camera)
int t_screen(lua_State* L) {
    target::V3 w{static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)),
                 static_cast<float>(luaL_checknumber(L, 3))};
    float sx = -1.f, sy = -1.f;
    bool on = false;
    if (env().camera) {
        float p[3], yaw, pitch, fov, aspect;
        env().camera(p, yaw, pitch, fov, aspect);
        on = target::project(w, {p[0], p[1], p[2]}, yaw, pitch, fov, aspect, sx, sy);
    }
    lua_pushboolean(L, on);
    lua_pushnumber(L, sx);
    lua_pushnumber(L, sy);
    return 3;
}

// __vimp_target.ray(x1, y1, z1, x2, y2, z2, flags, ignore) -> hit, ex, ey, ez, nx, ny, nz, entity, source
int t_ray(lua_State* L) {
    target::V3 a{static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)),
                 static_cast<float>(luaL_checknumber(L, 3))};
    target::V3 b{static_cast<float>(luaL_checknumber(L, 4)), static_cast<float>(luaL_checknumber(L, 5)),
                 static_cast<float>(luaL_checknumber(L, 6))};
    int flags = static_cast<int>(luaL_optinteger(L, 7, -1));
    Entity ignore = entityFromHandle(luaL_optinteger(L, 8, 0));
    target::V3 d = b - a;
    float maxD = target::len(d);
    if (maxD < 1e-4f) {
        lua_pushboolean(L, 0);
        return 1;
    }
    d = d * (1.f / maxD);
    float best = maxD + 1.f;
    target::V3 at, n;
    Entity hitEnt;
    const char* source = nullptr;
    float t;
    target::V3 gAt, gN;
    Entity gEnt;
    if (gameRay(a, b, flags, ignore, t, gAt, gN, gEnt) && t <= maxD + 0.01f) {
        best = t, at = gAt, n = gN, hitEnt = gEnt, source = "game";
    }
    if (env().targets) {
        for (auto& tg : env().targets()) {
            if (!tg.ent.valid() || tg.ent == ignore) continue;
            target::Box box{{tg.pos[0], tg.pos[1], tg.pos[2]}, {tg.half[0], tg.half[1], tg.half[2]}, tg.heading};
            target::V3 bn;
            // The game's hit stands unless ours is clearly nearer (the box is rougher than the model).
            if (target::rayBox(a, d, maxD, box, t, bn) && t < best - 0.05f) {
                best = t, at = a + d * t, n = bn, hitEnt = tg.ent, source = "vimp";
            }
        }
    }
    if (!source) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, 1);
    for (float v : {at.x, at.y, at.z, n.x, n.y, n.z}) lua_pushnumber(L, v);
    lua_pushinteger(L, entityHandle(hitEnt));
    lua_pushstring(L, source);
    return 9;
}

// __vimp_target.info(entity) -> type, server id (-1 none), net id (0 none)
int t_info(lua_State* L) {
    Entity e = entityFromHandle(luaL_checkinteger(L, 1));
    if (!e.valid()) {
        lua_pushinteger(L, 0);
        lua_pushinteger(L, -1);
        lua_pushinteger(L, 0);
        return 3;
    }
    if (env().targets) {
        auto ts = env().targets();
        if (const Env::Target* t = findTarget(ts, e)) {
            lua_pushinteger(L, t->type);
            lua_pushinteger(L, t->serverId);
            lua_pushinteger(L, t->netId);
            return 3;
        }
    }
    int type = 0;
    if (ENTITY::DOES_ENTITY_EXIST(e)) {
        if (ENTITY::IS_ENTITY_A_PED(e)) type = 1;
        else if (ENTITY::IS_ENTITY_A_VEHICLE(e)) type = 2;
        else if (ENTITY::IS_ENTITY_AN_OBJECT(e)) type = 3;
    }
    lua_pushinteger(L, type);
    lua_pushinteger(L, -1);
    lua_pushinteger(L, 0);
    return 3;
}

// __vimp_target.from_net(net id) -> entity (0: none here)
int t_from_net(lua_State* L) {
    lua_Integer net = luaL_checkinteger(L, 1);
    if (env().targets)
        for (auto& t : env().targets())
            if (t.netId == net && net > 0) {
                lua_pushinteger(L, entityHandle(t.ent));
                return 1;
            }
    lua_pushinteger(L, 0);
    return 1;
}

// The FiveM names, over the host functions above. Runs after the preludes, so these win over the
// natives of the same name (the prelude's _G lookup only fills names that are not set).
const char* kTargetLua = R"LUA(
local T = __vimp_target
__vimp_target = nil
local function xyz(x, y, z)
	if type(x) ~= 'number' and x ~= nil then return x.x, x.y, x.z end
	return x or 0.0, y or 0.0, z or 0.0
end

function GetScreenCoordFromWorldCoord(x, y, z)
	return T.screen(xyz(x, y, z))
end
World3dToScreen2d = GetScreenCoordFromWorldCoord
-- FiveM's GetScreenCoordFromWorldCoord answers false and -1, -1 behind the camera, as here.

local function cam()
	local x, y, z, yaw, pitch, fov = T.cam()
	if not x then return nil end
	return x, y, z, yaw, pitch, fov
end
function GetFinalRenderedCamCoord()
	local x, y, z = cam()
	return vector3(x or 0.0, y or 0.0, z or 0.0)
end
-- Degrees, as FiveM: x pitch, y roll, z yaw (heading), so the usual RotationToDirection works.
function GetFinalRenderedCamRot(_)
	local x, _, _, yaw, pitch = cam()
	if not x then return vector3(0.0, 0.0, 0.0) end
	return vector3(math.deg(pitch), 0.0, math.deg(yaw))
end
function GetFinalRenderedCamFov()
	local x, _, _, _, _, fov = cam()
	return x and fov or 50.0
end
GetGameplayCamCoord = GetFinalRenderedCamCoord
GetGameplayCamCoords = GetFinalRenderedCamCoord
GetGameplayCamRot = GetFinalRenderedCamRot
GetGameplayCamFov = GetFinalRenderedCamFov

-- Shape tests: answered at once (synchronous), kept until GetShapeTestResult reads them.
local tests, nextTest = {}, 0
local function startTest(x1, y1, z1, x2, y2, z2, flags, ignore)
	local hit, ex, ey, ez, nx, ny, nz, ent, source = T.ray(x1, y1, z1, x2, y2, z2, math.floor(tonumber(flags) or -1), math.floor(tonumber(ignore) or 0))
	nextTest = nextTest % 0x7FFFFFFF + 1
	if hit then
		tests[nextTest] = { true, vector3(ex, ey, ez), vector3(nx, ny, nz), ent, source }
	else
		tests[nextTest] = { false, vector3(0.0, 0.0, 0.0), vector3(0.0, 0.0, 0.0), 0, nil }
	end
	return nextTest
end
function StartShapeTestLosProbe(x1, y1, z1, x2, y2, z2, flags, ignore, _)
	return startTest(x1, y1, z1, x2, y2, z2, flags, ignore)
end
StartExpensiveSynchronousShapeTestLosProbe = StartShapeTestLosProbe
StartShapeTestRay = StartShapeTestLosProbe
_StartShapeTestRay = StartShapeTestLosProbe
-- retval (2 done, 0 no such test), hit, endCoords, surfaceNormal, entityHit
function GetShapeTestResult(h)
	local r = tests[h]
	if not r then return 0, false, vector3(0.0, 0.0, 0.0), vector3(0.0, 0.0, 0.0), 0 end
	tests[h] = nil
	return 2, r[1], r[2], r[3], r[4]
end
function GetShapeTestResultIncludingMaterial(h)
	local s, hit, e, n, ent = GetShapeTestResult(h)
	return s, hit, e, n, 0, ent
end

-- VI:MP: the camera's ray in one call: hit, endCoords, surfaceNormal, entity, and who answered
-- ('game': the game's shape test; 'vimp': VI:MP's own ray against the entities it knows).
function RaycastGameplayCamera(distance, flags, ignore)
	local x, y, z, yaw, pitch = cam()
	if not x then return false, vector3(0.0, 0.0, 0.0), vector3(0.0, 0.0, 0.0), 0, nil end
	local d = tonumber(distance) or 10.0
	local fx, fy, fz = -math.sin(yaw) * math.cos(pitch), math.cos(yaw) * math.cos(pitch), math.sin(pitch)
	local hit, ex, ey, ez, nx, ny, nz, ent, source = T.ray(x, y, z, x + fx * d, y + fy * d, z + fz * d,
		math.floor(tonumber(flags) or -1), math.floor(tonumber(ignore) or PlayerPedId()))
	if not hit then return false, vector3(0.0, 0.0, 0.0), vector3(0.0, 0.0, 0.0), 0, nil end
	return true, vector3(ex, ey, ez), vector3(nx, ny, nz), ent, source
end

-- What an entity is: 0 none, 1 ped, 2 vehicle, 3 object.
function GetEntityType(e)
	local t = T.info(math.floor(tonumber(e) or 0))
	return t
end
function IsEntityAPed(e) return GetEntityType(e) == 1 end
function IsEntityAVehicle(e) return GetEntityType(e) == 2 end
function IsEntityAnObject(e) return GetEntityType(e) == 3 end
-- VI:MP: the server id of the player an entity is or belongs to (a car: its owner), -1 for none.
function GetEntityServerId(e)
	local _, sid = T.info(math.floor(tonumber(e) or 0))
	return sid
end
function NetworkGetNetworkIdFromEntity(e)
	local _, _, net = T.info(math.floor(tonumber(e) or 0))
	return net
end
PedToNet = NetworkGetNetworkIdFromEntity
VehToNet = NetworkGetNetworkIdFromEntity
ObjToNet = NetworkGetNetworkIdFromEntity
function NetworkGetEntityIsNetworked(e) return NetworkGetNetworkIdFromEntity(e) > 0 end
function NetworkGetEntityFromNetworkId(net) return T.from_net(math.floor(tonumber(net) or 0)) end
NetToEnt = NetworkGetEntityFromNetworkId
NetToPed = NetworkGetEntityFromNetworkId
NetToVeh = NetworkGetEntityFromNetworkId
NetToObj = NetworkGetEntityFromNetworkId
function NetworkDoesNetworkIdExist(net) return NetworkGetEntityFromNetworkId(net) ~= 0 end
NetworkDoesEntityExistWithNetworkId = NetworkDoesNetworkIdExist
-- A player's ped: their player index (GetPlayerServerId takes it), else -1.
function NetworkGetPlayerIndexFromPed(ped)
	local t, sid = T.info(math.floor(tonumber(ped) or 0))
	if t ~= 1 or sid < 0 then return -1 end
	return GetPlayerFromServerId(sid)
end
function IsPedAPlayer(ped) return NetworkGetPlayerIndexFromPed(ped) ~= -1 end
)LUA";

}  // namespace

// Called by startResource after the preludes.
bool installTarget(lua_State* L, std::string& err) {
    const luaL_Reg fns[] = {{"cam", t_cam}, {"screen", t_screen}, {"ray", t_ray}, {"info", t_info}, {"from_net", t_from_net}, {nullptr, nullptr}};
    luaL_newlib(L, fns);
    lua_setglobal(L, "__vimp_target");
    if (luaL_loadbuffer(L, kTargetLua, strlen(kTargetLua), "@vimp/target.lua") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
        err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return false;
    }
    return true;
}

}  // namespace scripts
