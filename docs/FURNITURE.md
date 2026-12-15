# Usable furniture

`ensure lisan-property` then `ensure lisan-furniture` (after `prompts`, `lisan-emotes`, `lisan-inventory`).

## Permission

`CanUsePropertyFurniture(player, owner)` calls `exports['lisan-property']:CanEnter` when that resource is started. With `dev=1` only, the Rust `FurnitureGrantAccess` stub remains for offline scripts.

## Uses

| `use` | Client | Server |
| --- | --- | --- |
| sit | Seat offset, emote, move to stand | Range check |
| sleep | Heal, short blackout wait | Sets bed respawn via `FurnitureSetBed` on `lisan-furniture:sleepDone` |
| eat | Slow heal + emote | Range check |
| shower | Clears blood/dirt/wetness natives | Range check |
| wardrobe | Outfit NUI (`GetPedDrawableVariation` / `SetPedComponentVariation`; syncs like normal edits) | Range check |
| storage | NUI → property stash | `lisan-property` `StashMove` (inside only) |
| safe | NUI deposit/withdraw | `lisan-property` `SafeMove` / `GetSafe` (one safe per property, not `safe:<id>:cash` accounts) |
| tv / radio | Frontend radio in range; channel + volume persisted in object state | Toggles `on`, `ch`, `vol`; `lisan-furniture:mediaAdjust` |
| gym | Lean emote + stamina native | One session per property per day (`FurnitureGym`) |
| light | Local entity lights hint | Toggles `lit`; optional preset `lp` in object state ([HOUSE_CUSTOM.md](HOUSE_CUSTOM.md)) |
| art | Placeholder frame label | Object state `img` (gallery id); real textures from `lisan/p5-social` |

All toggles and media state go through `exports.objects:SetState` on the server.

## Property integration

- Entering a property fires `propertyEntered` → `exports.objects:RefreshPlayer` and client `lisan-house:inside` (furniture prompts only while inside).
- Exiting clears streaming state the same way.
- Bed respawn on revive checks `CanEnter` for the saved property; otherwise default spawn.

## Build mode alignment

`lisan-build` sets `state.use` from `data/furniture.json` on purchase.

## Tests

- `cargo test -p vimp-server house_phase1` — buy, enter, place pieces, safe, bed, visitor denied, build gate
- `cargo test -p vimp-server house_custom` — customization, templates, mailbox ([HOUSE_CUSTOM.md](HOUSE_CUSTOM.md))
- `cargo test -p vimp-server property` and `furniture` unit tests

In-game checks remain per `docs/ROADMAP.md`.