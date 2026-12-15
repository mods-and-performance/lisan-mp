# Build mode

Enable the built-in resource on a private development server. Use a disposable database when testing substitute models.

```cfg
set vimp_db build-test.sqlite
set dev 1
set build_proxy 1
set build_limit 40
ensure lisan-build
```

Use a client with NUI enabled and the updated plugin. The window must be borderless or windowed. Give the editor a cash balance via the [economy](ECONOMY.md). Run `/build lake` at the center of the room. The command supplies `property:lake` and remembers the first editor's server position and routing bucket for that ID until restart. The radius is 12 metres. The default ID is `sandbox`. Reopen at the same location after restart.

## Models

[The catalogue](../server/builtin/lisan-build/data/furniture.json) includes 100 candidate furniture names across 12 categories. The names are guesses for asset lookup. The local ViceHook data lists native calls and does not establish these names or dimensions. The one documented object key is `69A90EE1885248A2`, listed separately in Decor as Spawn test object. Its appearance is unknown. See [the spawn experiments](../vicehook/docs/SPAWNING.md) and [the object registry](OBJECTS.md).

A star marks a locked candidate. Only with both dev and build_proxy set to 1 does the editor substitute the test object for every missing model. This charges real in-server cash and persists the substitute key. Clear these test placements before switching to real models. For a confirmed asset, set model to its 16 hex digits without a prefix and verified to true. Keep IDs stable. Never derive the full key from a 32-bit hash. Add size in metres as [width, depth, height] when measured. No dimensions have been measured. Prices are provisional. The use field is metadata for later interactions.

## Controls

| Action | Controller | Keyboard |
| --- | --- | --- |
| Category / item | D-pad horizontal / vertical | Left-right / up-down |
| Preview, pick up, place, confirm | Cross | Enter |
| Back, cancel, exit | Circle | Backspace |
| Move relative to camera | Left stick | WASD |
| Raise / lower | R2 / L2 | Page Up / Page Down |
| Rotate | L1 / R1 | Q / E |
| Fine / coarse | Square | F |
| Cycle free, 15, 45, 90 degrees | Triangle | R |
| Snap origin to ground | L3 | G |
| Sell selected piece in Placed | R3 | Delete |
| Clear furniture in Placed | View / Select | C |

Go left from Seating to reach Placed. The original stays visible during a move until the server accepts it. Sell and clear show the refund before confirmation. The top bar shows available cash and furniture count. If a model fails to spawn, back out and retry. A missed floor probe retains the previous height. Manual height adjusts for model pivots.

## Server integration

The command is a trusted sandbox tool. For a fixed room, call the server export with the authoritative center, radius (up to 50 metres) and bucket.

```lua
local ok = exports['lisan-build']:Enter(src, 'property:12', {x=10,y=20,z=3}, 8, 12)
```

The permission function `permitted` requires dev=1 or the ACE `lisan.build`. Both grant broad editing and refund rights. Only grant these to trusted staff. Before public use, replace this function with the property ownership check and replace the command's sandbox anchor with property data. No dependency on the parallel property resource is required.

Every edit consumes a server-issued token and rechecks permission, player position and bucket. The server validates target origins in 3D, reads prices from its catalogue, checks the current property inventory, and serializes wallet operations by owner. The cap counts all registry objects under the owner, defaults to 40 and clamps to 1–48. Only persistent furniture in this bucket with recognised IDs and paid amounts appears in Placed. Moves cost nothing. A sale refunds the recorded purchase price to the current editor. Clear applies the same rule to the displayed inventory. Concurrent inventory changes require a fresh confirmation.

The [registry](OBJECTS.md) saves automatically. The economy ledger uses the order token as a request ID. On failed creation a separate undo credit is attempted for the same account. Check logs for `Build refund required` on failure or disconnect. Wallet commits and asynchronous placement saves are separate writes. An abrupt shutdown between them can require manual reconciliation.

## Verification

Offline tests cover simulated controller input, locked models, placement, rotation, floor snapping, confirmation, bad numbers, distance, bucket, permission, replay, stale inventory, cap, insufficient funds, moves, sales and clear. The ledger test uses the real SQLite worker and registry.

In game, verify controller isolation on the installed ViceHook version, NUI display, preview alignment, transparency, collision, radians and pivot, interior floor selection, and a second client inside and outside the bucket. Reconnect and restart with the same database to check persistence. Verify each actual model before enabling it.
