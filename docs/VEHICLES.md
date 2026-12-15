# Owned vehicles

Set `set vimp_db "roleplay.sqlite"` in server.cfg. The SQLite file is relative to
that config. Without it the garage lasts only for the server session. The owner
is the same install identity used by the economy. Legacy clients fall back to
`name:<name>`, which is unsafe for valuable property on a public server.

## Server resources

Use the player's numeric server id and a VI vehicle model hash. Lua signed
integers preserve the 64 model bits. This example grants one car and requests a
spawn at a garage exit. Call the grant once on purchase.

```lua
local function deliver(player, model, x, y, z, heading)
    local id = exports.vimp:GiveVehicle(player, model)
    if not id then return end
    SetVehicleNumberPlateText(id, "LISAN")
    SetVehicleFuelLevel(id, 80)
    if exports.vimp:SpawnVehicle(player, id, x, y, z, heading) then
        return id
    end
end
```

| Server export | Result |
| --- | --- |
| `GiveVehicle(player, model)` | Permanent garage id or nil |
| `ListVehicles(player)` | Rows with id, model, plate, fuel, health, position, state and optional net |
| `SpawnVehicle(player, id [, x, y, z, heading])` | True when reserved. Omit coordinates to reuse the last position. Supply them on first delivery, since the initial position is zero. |
| `StoreVehicle(player, id)` | True when scheduled for deletion on the next tick |
| `ReleaseVehicle(player, id)` | Moves the owner's impounded car to stored. No automatic fee. |

Without the owner (for resources such as `lisan-garages`, [GARAGES.md](GARAGES.md)):

| Server export | Result |
| --- | --- |
| `ListAllVehicles()` | Every car, rows as above plus `owner` (account) |
| `GetVehicleInfo(id)` | One car's row with `owner`, or nil |
| `ImpoundVehicle(id)` | Stored or out to impounded (a car that is out leaves the world on the next tick). False if already impounded |
| `DeleteVehicle(id)` | Gone for good: hidden at once, its entity removed, its rows deleted by the next save. Ids are not reused while the server runs |
| `GetPlayerVehicle(player)` | The car the player sits in, from the synced nodes: `net`, `seat`, `driver`, `model` (0 until known), `preset`, `primary`, `secondary` (paint node 8, 0 until known) and `id` when it is a saved car that is out. Nil on foot |

`GetVehiclePaintPreset(id)` and `SetVehiclePaintPreset(id, preset)` read and write the preset (server). A client script
may call `DeleteVehicle(handle)` to delete a car its game holds (FiveM's takes a pointer; here the handle).

`CreateVehicle(model,x,y,z,heading,true,true,owner)` gives and reserves a new
car. It returns the garage id or zero. The optional owner defaults to the event
source. The two compatibility flags are ignored. Heading is in radians.
Use the permanent id for server property calls. The row's `net` is a temporary
network id, zero while allocation is pending. Use the local entity handle on
clients. Client setters target the locally owned car. Other copies are read-only
through the garage API.

* `GetVehicleNumberPlateText` and `SetVehicleNumberPlateText` use up to eight printable ASCII bytes.
* `GetVehicleColours` and `SetVehicleColours` use primary and secondary VI item hashes.
* `GetVehicleMod(car, slot)` and `SetVehicleMod(car, slot, item)` use VI slot and item hashes. Missing slots return -1. Eight slots fit per car. Existing slots take priority over newly discovered parts.
* `GetVehicleFuelLevel` and `SetVehicleFuelLevel` use 0 to 100. Resources manage consumption.
* `GetVehicleEngineHealth` and `SetVehicleEngineHealth` use the build's engine scale, -4000 to 1000.

Check purchases and permissions on the server. An owner can report cosmetic,
fuel and engine changes. Do not use plate text or reported state as proof of
ownership or payment. Gate impound release in the resource if charging fees.
The economy debit is asynchronous and has a separate transaction, so this
module leaves pricing and refund policy to the resource.

## Lifecycle and transport

The server reserves a stored row synchronously and creates its vehicle entity
in the owner's bucket. A second spawn fails until storage finishes. Spawn failure,
loss of the entity, or no first pose within 20 seconds returns it to storage.
An ordinary disconnect stores the latest known state. At database startup a
transaction changes every remaining out row to impounded. Positions are sampled
every two seconds and again on storage or leave. Changes queue on the existing
SQLite worker. A crash can lose the latest unflushed sample.

Reliable blob 21 starts with a little-endian u16 network id. The server sends
just the id to delete, appends properties to update, or appends model (u64),
position and heading (four floats) and properties to spawn. Only the active
owner can submit updates for that net id. Server-owned node 13 carries the same
92 property bytes to observers through normal range and bucket filtering,
including late entry. The layout is plate[8] padded with zeros, fuel and engine
(f32), preset and two paint items (u32), then eight u32 slot/item pairs.
Existing appearance, paint, pose and follow paths continue to handle the car.

## Build 1794606036

The evidence below comes from `vicehook/data/natives-1794606036.json` and the
existing guarded appearance reader in `client/clothes.h`. No in-game verification
was performed for this change.

| Capability | Evidence and limits |
| --- | --- |
| Engine | The catalog corroborates GET_VEHICLE_ENGINE_HEALTH and SET_VEHICLE_ENGINE_HEALTH. |
| Paint | GET_VEHICLE_COLOURS is inferred-medium and has opaque outputs. The garage uses the existing preset and colour item reader. The catalog lists the preset (6641A3E95C5A9BCF), fit (F8D9720AB9633C40) and unfit (BAF45734DD937C4E) commands as unnamed. Their roles are inferred. |
| Fitted parts | SET_VEHICLE_MOD_KIT is inferred-medium. The existing slot lookup (5F92584040AFFA8F) is absent from this catalog and gated by native availability. The fallback reads the existing signature-checked 1.0.2.1 fitted-parts layout. Applying arbitrary model-specific slots needs live validation. Keep same_look enabled. |
| Plate and fuel | GET_VEHICLE_PLATE_TYPE is inferred-medium. No plate-text pair or fuel-level pair is named. Both values persist and replicate as script metadata. Plate lettering on the mesh and game fuel are unchanged. |

## In-game checks

1. Deliver a supported model, try to spawn twice, drive, park, store and retrieve.
2. Compare the owner's paint, fitted parts, engine and script plate with a second
   client before and after streaming out and back in. Check a late join.
3. Move the owner between buckets and verify the old observers lose the car.
4. Disconnect and rejoin, then restart the server with a car out and verify
   impound, release and retrieval at the saved position.
