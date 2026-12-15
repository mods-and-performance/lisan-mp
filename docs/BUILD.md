# Build mode

Enable the built-in resource on a private development server. Use a disposable database when testing substitute models.

```cfg
set vimp_db build-test.sqlite
set dev 1
set build_proxy 1
set build_limit 40
ensure lisan-property
ensure lisan-build
```

Use a client with NUI enabled and the updated plugin. The window must be borderless or windowed. Give the editor a cash balance via the [economy](ECONOMY.md).

## Public / property use

- **Permission:** `lisan-property` `CanBuild` — owner always; key holders when the owner enables **keys build** (`SetKeysBuild` / `IsKeysBuild`). Staff may still use `dev=1` or ACE `lisan.build`.
- **Area:** `GetBuildZone(id)` — spawn (or door) as centre, `property_build_radius` (default 24 m), property routing bucket, owner `property:<id>`.
- **Entry:** `exports['lisan-build']:EnterProperty(src)` when inside, or `exports['lisan-build']:Enter(src, owner, center, radius, bucket)` from another script. `/build` uses `EnterProperty` when inside a home; otherwise the `property:<name>` sandbox (`dev` / ACE only).
- **Placements:** `state.use` and catalogue prices come from `data/furniture.json`.

## Models

[The catalogue](../server/builtin/lisan-build/data/furniture.json) includes candidate furniture across categories. With `dev` and `build_proxy`, missing models use the spawn test object (`0x69A90EE1885248A2`). See [OBJECTS.md](OBJECTS.md) and [PROPS.md](PROPS.md).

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

## Server integration

Every edit consumes a server-issued token and rechecks permission, player position, and bucket. Wallet operations use the order token as the ledger request id. The object registry persists with `vimp_db`.

## Verification

Offline: `cargo test -p vimp-server` — `furniture_orders` (build editor), `house_phase1` (with property). In-game: bucket isolation, persistence, and real models per catalogue.