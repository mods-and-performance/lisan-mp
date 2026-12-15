# Resources and scripts (FiveM-compatible)

VI:MP runs resources shaped like FiveM's: a folder with an `fxmanifest.lua` and Lua 5.4 scripts for the server, the
client, or both, started from `server.cfg`. The goal is to copy a FiveM resource into `resources\` and have it work
unchanged (the test case is pma-voice). `docs/FIVEM-COMPAT.md` has the full picture.

```
vimp-server --cfg server.cfg [--resources folder]
```

`server.cfg`: `ensure`/`start`/`stop`, `set`/`setr`/`sets` (convars; `setr` also reaches the clients), `exec`.
`[category]` folders inside `resources\` are walked as in FiveM. What you type in the server window runs as a
command (`RegisterCommand`, source 0). `testdata\example` is a small working example.

See [Server economy](ECONOMY.md) for asynchronous server Lua wallet operations.

## Status

| Part | Status |
|---|---|
| `fxmanifest.lua`, globs, dependencies, `convar_category` | done (`server/src/resources.rs`) |
| Server scripts: one Lua state per resource | done (`server/src/script.rs`, `prelude.lua`) |
| Events: AddEventHandler, RegisterNetEvent, TriggerEvent, TriggerClientEvent(Internal), `source`, GetInvokingResource | done |
| Threads: CreateThread, Wait, SetTimeout, promise, Citizen.Await | done |
| Exports between resources, function references | done |
| Convars, commands, msgpack, json, vector2/3/4, GetHashKey | done |
| State bags: Player(id).state, GlobalState, Entity(id).state, AddStateBagChangeHandler | done; replicated to clients |
| Players: GetPlayers, GetPlayerName, GetPlayerPed, GetEntityCoords, DropPlayer, `vimp:<name>` identifiers | done |
| Events playerJoining, playerDropped, onResourceStart | done |
| Routing buckets: Set/GetPlayerRoutingBucket, Set/GetEntityRoutingBucket, SetRoutingBucketPopulationEnabled, SetRoutingBucketEntityLockdownMode | done (`server/src/routing.rs`): see below |
| ACE permissions | done (`server/src/ace.rs`) |
| Client scripts in vimp.asi | done (`client/scripts.cpp`) |
| JS scripts | no (skipped with a warning) |
| Voice (Mumble* functions) | state only, no audio yet |
| NUI (resource HTML pages) | not yet |

## Routing buckets

Separate worlds on one server, as in FiveM. Everyone starts in bucket 0. A player in one bucket gets nothing of another:
no entities (players, their cars, the crowd), voice, car music, hits, hurts or taken cars, street hosting, robberies,
police or taken cash spots, map markers, and `/tp` and `/bring` do not find them. Chat, join/leave lines and replicated
state stay global. A player's entities go with them; `SetEntityRoutingBucket` moves one alone (a player's ped is the
player). Changing bucket tells the player's game that everything of the old bucket is gone, takes markers off both
sides, and takes them out of a robbery. `SetRoutingBucketPopulationEnabled(b, false)`: nobody in `b` runs a crowd.
Entity lockdown `relaxed`: no crowd either, players' own cars still go; `strict`: no entity may be claimed at all.

VI:MP extras: `AllocateRoutingBucket(key)` hands out a bucket (1000 and up) that no other resource holds and nobody stands
in, the same one for the same key until `ReleaseRoutingBucket(bucket)`; keys are per resource. `TeleportPlayer(id, x, y,
z, heading?, label?)` and server-side `SetEntityCoords(GetPlayerPed(id), x, y, z)` send the player there with the game's
own teleport (as `/tp`).

## On the wire

Client files, events, state bags and replicated convars travel as *blobs* (`docs/PROTOCOL.md`). The server only
sends them to a vimp.asi that said HELLO_SCRIPTS.

## Client targeting (ox_target, qtarget, look-at menus)

Client Lua gets FiveM-shaped helpers for aiming at players and vehicles. They are installed when a resource starts
(`client/scripts_target.cpp`, maths in `client/target.h`, wired from `vimp.cpp`).

**Screen position** — `GetScreenCoordFromWorldCoord` / `World3dToScreen2d` use the same projection as the name tags
(`projectWith` in `client/ui.h`, camera read on build 1.0.2.1: yaw = `rot.z`, pitch = `rot.x`, radians). Normalised
`0..1` coordinates, `(0,0)` top left. Behind the camera or nearer than 0.2 m: `false` and `-1, -1`.

**Camera** — `GetGameplayCamCoord` / `GetFinalRenderedCamCoord`, `GetGameplayCamRot` / `GetFinalRenderedCamRot`
(degrees: pitch, roll 0, yaw), `GetGameplayCamFov` (degrees).

**Raycast** — `StartShapeTestLosProbe`, `StartExpensiveSynchronousShapeTestLosProbe`, `StartShapeTestRay`, and
`GetShapeTestResult` / `GetShapeTestResultIncludingMaterial`. Each probe runs at once (no async native wait).

The ray tries **both**:

1. The game's shape test on build 1.0.2.1: `START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE` and
   `GET_SHAPE_TEST_RESULT` (ViceHook natives).
2. **VI:MP's fallback** — axis-aligned boxes around entities the client knows: your ped, your cars, other players'
   copies, their cars, crowd copies (`scriptTargets` in `vimp.cpp`).

The nearer hit wins; VI:MP's box hit only replaces the game's when it is at least 0.05 m closer (boxes are rougher
than models). `RaycastGameplayCamera(distance, flags?, ignorePed?)` returns an extra string:
`"game"` or `"vimp"` for who answered.

**Entity identity** — `GetEntityType` (0 none, 1 ped, 2 vehicle, 3 object), `GetEntityServerId` (player owner, `-1`
for crowd/unknown), `NetworkGetNetworkIdFromEntity` / `NetToPed` / `NetToVeh` (a player's net id is their server id),
`NetworkGetPlayerIndexFromPed`, `IsPedAPlayer`.

Offline maths only (no server): `build/client/Release/scripts_test.exe --math`.

## Testing without the game

`vimp-bot --scripts` says HELLO_SCRIPTS and prints what it receives; `--event name:hex` sends an event with its
arguments in msgpack. An example with pma-voice (a player joins radio 5):

```
vimp-server --cfg pma.cfg --resources C:\fivem-resources
vimp-bot --count 1 --prefix radio --event pma-voice:setPlayerRadio:9105
```
