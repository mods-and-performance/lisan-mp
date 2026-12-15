# Placed objects

Server resources own placements. Clients create local, frozen copies. The owner string groups records and is visible to nearby players. Check permissions in the resource before acting on any player request. Keep secrets and inventory contents out of replicated state.

## Server Lua

Enable SQLite with `set vimp_db world.sqlite` in server.cfg for persistent placements. The server loads them before resources start. Query existing records before seeding a house.

```lua
local objects = exports.objects
local owner = 'property:12'
if #objects:GetByOwner(owner) == 0 then
    local id = assert(objects:Create(0x69A90EE1885248A2, vector3(10,20,3), {0,0,0}, {
        bucket = 12, owner = owner, persistent = true, state = {open = 0}
    }))
    assert(objects:Move(id, {10,21,3}, {0,0,1.57}, 12))
    assert(objects:SetState(id, 'open', 1))
    -- objects:SetState(id, 'open', nil) clears the key
    -- objects:Remove(id) deletes the placement
end
```

- `Create(model, coords, rot[, options])` returns a positive placement ID or nil for an invalid placement or persistent creation without a database. Pass the game's nonzero 64-bit model key as a Lua integer (hex literals preserve the high bit). Coordinates and rotation accept vector3, arrays or x/y/z tables. Rotation passes all three components in radians directly to SET_ENTITY_ROTATION in order 2. The build tool converts degree snap increments to radians, and furniture converts seat offsets from degrees before adding object yaw. Verify the pivot in game.
- Defaults are bucket 0, empty owner, transient lifetime and empty state. Owner is at most 64 UTF-8 bytes. State supports eight keys of 1–32 bytes each, with boolean, numeric or string values of at most 64 bytes each after MessagePack encoding. Invalid argument types can raise Lua errors.
- `Move(id, coords, rot[, bucket])` keeps the bucket when omitted. `Remove(id)`, `Move` and `SetState(id, key, value)` return success booleans. State is metadata. A resource decides what opening a safe or switching a TV on does.
- `GetByOwner(owner)` returns an array of copies with id, model, coords, rot, bucket, owner, persistent and state. The two triples are indexed from 1.
- The database worker coalesces changes per ID each tick and stores snapshots in the SQLite kv namespace `vimp:objects:1`. Empty values mark deleted IDs so they stay retired. A successful call updates memory immediately. Disk writes are asynchronous and failures go to the server log. Transient objects last until removal or server shutdown.

## Client Lua

```lua
AddEventHandler('objects:streamIn', function(id, entity, owner, state)
    print('local prop', id, entity, owner, state.open)
end)
AddEventHandler('objects:changed', function(id, entity, owner, state)
    -- Move or state update, with the full current state
end)
AddEventHandler('objects:streamOut', function(id, entity, owner, state)
    -- Drop any cached handle here
end)
for _, prop in ipairs(exports.objects:GetByOwner('property:12')) do
    print(prop.id, prop.entity, prop.owner, prop.state.open)
end
```

The client query covers locally spawned objects, including those present when a resource starts. The server ID survives streaming. Entity handles are local and temporary. Stream-in fires after creation and placement. Stream-out can also mean the game already deleted the entity. A failed spawn retries after 15 seconds.

## Streaming and offline evidence

Each tick selects the nearest 64 placements within 100 metres in 3D in the player's routing bucket, breaking ties by ID. Reliable blob 24 sends removals first (just a little-endian u32 ID), then new or changed snapshots. A snapshot contains ID, u64 model, six f32 values (position then rotation), u32 bucket, owner and pairs of key and MessagePack value through end of packet. Each variable field has a u8 byte length. Disconnects clear local copies. A generation check discards late async results after removal or rejoin.

Evidence below is from [the build catalogue](../vicehook/data/natives-1794606036.json). IDs are hexadecimal. All entries except the inferred-medium async creator are marked corroborated.

| Native | ID | JSON line and use |
| --- | --- | --- |
| REQUEST_MODEL | 9DB903CF05D701C5 | 856, key and false |
| HAS_MODEL_LOADED | 622A2E49ED7C4747 | 476, poll for up to 60 frames |
| VI_CREATE_OBJECT_ASYNC | B5D931480F975EE7 | 1449, 11 cells via ViceHook spawnObject |
| SET_MODEL_AS_NO_LONGER_NEEDED | D742B065B5269106 | 1019, release preload |
| DOES_ENTITY_EXIST | D1F0E9882BD42914 | 141, validate local reference |
| SET_ENTITY_COORDS_NO_OFFSET | 53E25C7ADC65CCAE | 972, place at model origin |
| SET_ENTITY_ROTATION | 0121BBE16337CEB2 | 990, vector, order 2, false |
| SET_ENTITY_COLLISION | F6BAC47309907DF6 | 969, true, true, false |
| FREEZE_ENTITY_POSITION | 294E68AB82610485 | 186, true |
| DELETE_OBJECT | 78DD3D9C6CE6EBD9 | 118, address of entity reference |
| DELETE_ENTITY | 42E65B68B32C7387 | 115, fallback if still present |

The catalogue has no synchronous CREATE_OBJECT or CREATE_OBJECT_NO_OFFSET. [ViceHook's implementation](../vicehook/src/spawn.cpp) resolves the current program's task type 0x5A67CA801EB43EC7 and waits on the spawn fiber. [Spawn experiments](../vicehook/docs/SPAWNING.md) record the test model and why literal task tokens are unsafe. The streaming wrappers declare 32-bit Hash, so the client passes the full key by raw invocation as in [the model probe](../client/probes.h). The async creator still gets a chance if preloading times out. The catalogue alone does not establish streaming key width, collision behavior or rotation units.

## Phase test

On a private test server set `set dev 1` in server.cfg and `dev=1` in the placing client's vimp.ini. Type `/testprop` to put one temporary prop two metres ahead at player Z. Repeat to replace it. Use `/testprop remove` or disconnect to clear it. The server accepts only these two actions in dev mode and computes the model, position and bucket itself.

Check a second client in the same bucket, then change bucket and walk out of range and back. Verify collision, rotation on each axis, live moves and state events, removal during loading and persistence after restart. These checks require the game and remain unverified.
