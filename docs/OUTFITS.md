# Player outfits

With same_look enabled, the client reads up to 72 ordered item and variant
hash pairs using the existing guarded clothes reader. It samples every two
seconds and confirms changes after half a second. The saved list follows the
player's license, falling back to the player name on legacy connections.
Names are not unique or authenticated. A server without vimp_db keeps saves
until shutdown. With vimp_db they live in the vimp:outfits namespace of kv.

## Lua

On the server, use a player server ID. On the client, use a player ped
handle. A client edit to a remote copy affects only that copy. For a
persistent change to another player, use the server API.

```lua
-- Server. Copy a saved outfit between players using an array of
-- { item = uint32, variant = uint32 } records in game order.
local pieces = exports.vimp:GetPlayerOutfit(sourceId)
if pieces then
    exports.vimp:SetPlayerOutfit(targetId, pieces)
end
```

GetPlayerOutfit and SetPlayerOutfit are also globals on the server.
The getter returns nil before the first save. A successful setter queues
application and persistence. It cannot confirm game compatibility.

On both sides, GetPedDrawableVariation and GetPedTextureVariation return
the item and variant at a **zero-based list position**, or -1 when absent.
SetPedComponentVariation(ped, position, item, variant) replaces that entry
or appends at the next position. GetPedPropIndex, GetPedPropTextureIndex
and SetPedPropIndex use the same list. ClearPedProp removes that position
and shifts later entries down. Empty outfits are rejected. Palette and
attach arguments are ignored. Use hashes read from this build. GTA V slot
numbers and drawable catalogs have no verified mapping here.

## Compatibility and live checks

Blob 19 begins with an empty client hello. The server replies with the
player's own ID and optional saved pieces, then sends same-bucket peers.
Clients without the hello continue to use clothing nodes. The client keeps
remote outfits across stream-out and discards them on bucket departure.
The game chooses which pieces fit the body. A partial restore is not
automatically written back. Model replication remains separate.

For a live check, change clothes on one client, join late on a second,
leave and re-enter streaming range, then move the second player out of
and back into the bucket. Restart the first client and the database-backed
server and compare the restored pieces. Check the look log for refusals,
missing pieces and failed build guards.
