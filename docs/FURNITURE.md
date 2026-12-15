# Usable furniture

`ensure lisan-furniture` after `prompts`, `lisan-emotes`, and `lisan-inventory`. Each placed object’s `state.use` (or `shared/config.lua` `ModelUse` fallback) drives a Hold Triangle / **E** prompt when the prop streams in.

## Permission

`CanUsePropertyFurniture(player, owner)` in `server/permissions.lua` is the only gate. It calls `exports['lisan-property']:CanEnter` when that resource is started; otherwise it uses `FurnitureCanUse`, backed by `FurnitureGrantAccess` until property core lands.

## Uses

| `use` | Client | Server |
| --- | --- | --- |
| sit | Seat offset, emote, move to stand | Range check |
| sleep | Heal, short blackout wait | Sets bed respawn via `FurnitureSetBed` on `lisan-furniture:sleepDone` |
| eat | Slow heal + emote | Range check |
| shower | Clears blood/dirt/wetness natives | Range check |
| wardrobe | Opens emote menu (outfits follow-up) | Range check |
| storage | NUI → `stash:property:<id>` | `MoveItem` |
| safe | NUI deposit/withdraw | `RemoveMoney` / `AddAccountMoney` on `safe:<id>:cash` and dirty wallet |
| tv / radio | State sync (audio relay TBD) | Toggles `on` / `ch` in object state |
| gym | Lean emote + stamina native | One session per property per day (`FurnitureGym`) |
| light | Local entity lights hint | Toggles `lit` in object state |

All toggles and media state go through `exports.objects:SetState` on the server.

## Build mode alignment

Codex `data/furniture.json` should set `state.use` on create. Until it ships, set `use` in `objects:Create` options or extend `Config.ModelUse`.

## Tests

- `cargo test -p vimp-server furniture` and `script` furniture test
- Offline client exes per roadmap (prompt flow covered by `prompts_test`)

In-game: prompts on streamed props, sit cancel, sleep respawn after revive, stash/safe with `vimp_db`, TV state visible to a second client — **not verified** in this worktree.