# House customization (Phase 1)

Server-authoritative per-property settings, saved in SQLite, replicated to everyone in the property routing bucket. Implemented in `server/builtin/lisan-property` (`server/house_custom.lua`, `client/house_custom.lua`).

## Interior styles

- Catalogue: optional `styles[]` on interior templates in `data/interiors.json` / `places.json` (`{ "id", "label", "entity_set" }`). Resolved through `exports.places:Resolve` from the property's `interior` field (`docs/PLACES.md`).
- Owner picks a style in the **Homes** app (`homes.custom.style`). The server stores `interior_style` and broadcasts `lisan-house:custom` with the matching `entity_set`.
- Client calls `ACTIVATE_INTERIOR_ENTITY_SET` (4-arg, args guessed — `docs/INTERIORS.md`) under `pcall` and logs the result.
- Dev: `set dev 1` or `set property_dev_styles 1` allows styles not listed on the template (for probing).

## Lighting

- **Whole house:** `lighting_mood` — `day`, `evening`, or `party` (`homes.custom.lighting`). Client clears or applies `SET_TRANSITION_TIMECYCLE_MODIFIER` only when a verified hash is configured; otherwise it logs and skips (`docs/HOUSE_CUSTOM.md` client table).
- **Per lamp:** object state `lp` (`warm`, `cool`, `daylight`, `candle`, `party`) and `lit`; set from Homes (`homes.custom.light.object`) or the furniture prompt.

## Decor

- Wall art (`use: art` in `data/furniture.json`): object state `img` (gallery image id from upcoming `lisan/p5-social`). Client shows a placeholder label until URLs exist.
- Rugs/plants: existing catalogue `decor` entries.

## Layout templates

- **Save:** `homes.custom.template.save` snapshots persistent furniture (`property:<id>`) inside the build zone.
- **Load:** `homes.custom.template.load` replaces furniture and charges the bank for catalogue price difference (`lisan-build` prices).
- **Share:** `homes.custom.template.share` returns an 8-character import code; friends use `homes.custom.template.import`.

## Visitors

- Doorbell: residents get phone notifications with **Let in** / **Ignore** (`homes.custom.doorbell.*`). Same admit rules as `/property letin`.
- Guest book: visitors (`homes.custom.guestbook`) and auto entries on guest/open/unlocked entry.
- Party mode: `homes.custom.party` turns on open house, stores a radio channel index, and emits `housePartyStarted` for a future events calendar.

## House name and mailbox

- `homes.custom.name` sets `display_name` (door prompt via client export `GetHouseDisplayName`).
- `exports['lisan-property']:MailboxDeliver(propertyId, entry)` appends a message or parcel for offline owners (`homes.custom.mailbox.claim`).

## Homes app

Shows furniture count/limit (`build_limit`), custom name, style, lighting mood, party flag, templates, guest book (owner), mailbox, and doorbell actions.

## Tables

| Table | Purpose |
| --- | --- |
| `property_custom` | Name, style, mood, party |
| `property_guestbook` | Visitor signatures |
| `property_layout_templates` | Saved layouts per owner |
| `property_layout_codes` | Share codes |
| `property_mailbox` | Messages and parcels |

## Tests

```bash
cargo test -p vimp-server house_custom
cargo test -p vimp-server property   # existing property suite
```

Rust tests live in `server/src/house_custom_tests.rs` (not `script.rs`).