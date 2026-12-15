# Crime Core (`lisan-crime`)

Phase 4 server-authoritative crime loop: property drug labs, gang turf, a daily-rotating black market, two staged heist plans (`Vice Bank` and `Jewellery Store`), and police evidence, fines, and jail time. Built-in resource at [`server/builtin/lisan-crime`](../server/builtin/lisan-crime).

```cfg
set vimp_db "server.sqlite"
ensure prompts
ensure lisan-jobs
ensure lisan-mdt
ensure lisan-property
ensure lisan-crime
```

`oxmysql` starts automatically. Economy, inventory, labs, turf, fines, evidence, and jail sentences persist in SQLite (`vimp_db`).

---

## 1. Drug Labs Inside Properties & Street Deals

Drug labs live inside owned `lisan-property` interiors (`data/crime.json`):

| Kind | Label | Install Cost | Supplies / Batch | Batch Time | Output | Street Price | Alert Risk |
|---|---|---|---|---|---|---|---|
| `weed` | Hydroponic Weed Lab | $15,000 | 2 × `lab_supplies` | 180 s | 4 × `weed_bag` | $350 | 15% |
| `meth` | Cook Station | $30,000 | 2 × `lab_supplies` | 240 s | 3 × `meth_bag` | $700 | 20% |
| `coke` | Cocaine Cutting Table | $45,000 | 3 × `lab_supplies` | 300 s | 2 × `coke_brick` | $1,200 | 25% |

- **Installation**: Only the property owner (`IsOwner`), while standing inside (`GetInside`), can install one lab per property (`/crime lab install <weed|coke|meth> [dirty|cash|bank]`). Installing spawns a persistent placed object in the property's routing bucket via `exports.objects:Create` (owner `crime:lab:<propertyId>`) and a bucket-scoped collection/status prompt.
- **Supplies & Production**: Buy `lab_supplies` at the black market and stock the lab (`/crime lab stock <n>`, owner or key holder inside). `TickLabs` converts supplies into ready batches over time and mirrors counts into SQLite and the placed object's state. Collect finished items into inventory with `/crime lab collect` or the lab prompt.
- **Police Raids**: On-duty police (`lisan-mdt:ValidateMdtAccess`) inside the property with an active MDT warrant on the lab owner (`lisan-mdt:HasActiveWarrant`) can run `/crime lab raid` (or `RaidLab`). A raid seizes all supplies and product, deletes the placed lab object and database row, records MDT evidence, and dispatches `10-66`.
- **Street Deals**: Prompt-based NPC buyers (`data/crime.json` `deals`, TODO coords) or `/crime sell <item> <amount>` exchange product for **dirty money** (`AddMoney(player, 'dirty', ...)`). Each deal rolls the product's `alertChanceBp` risk to alert police (recording MDT evidence + `10-31` dispatch) and pays a cut to the crew owning the turf zone.
- **Property Release**: When `propertyReleased` fires (sold/evicted/repossessed), any lab in that property is cleaned up automatically.

---

## 2. Gang Turf

Zones are defined in [`server/builtin/lisan-crime/data/turf.json`](../server/builtin/lisan-crime/data/turf.json) supporting both **circle** (`center` + `radius`) and **polygon** (`points` 2D XY vertices + `center` for the blip). All seeded coordinates are marked `coordsTodo: true` pending in-game survey.

- **Capture**: `TickTurf` inspects online crew members (`exports.vimp:GetCrew`) in bucket `0` inside each zone:
  - One crew holding uncontested advances capture progress until `captureSeconds` (default 300 s, override with `crime_turf_capture_seconds`), transferring ownership and logging MDT evidence.
  - Two or more rival crews present simultaneously mark the zone **contested** and pause capture progress until rivals are cleared.
  - An empty zone decays unfinished capture progress back toward 0.
- **Map Display**: Each zone publishes a `prompts` blip (`blip = true`, `marker = true`) showing `<Zone Name> (<Owner Crew or Unclaimed>)` and broadcasts `lisan-crime:turfSync` whenever ownership changes.
- **Street-Deal Cut**: Street deals inside an owned turf zone credit `cutBp` (15–20%) of the gross deal into `crime_turf.bank`. Outsiders pay the cut out of their payout; owning crew members keep 100% while still crediting the crew treasury. Crew leaders and officers claim dirty money via `/crime turf claim <zoneId>` (`ClaimTurfBank`).

---

## 3. Black Market (Daily Rotating Hidden Vendor)

Configured in [`server/builtin/lisan-crime/data/blackmarket.json`](../server/builtin/lisan-crime/data/blackmarket.json) (`coordsTodo: true` placeholders):

- **Daily Rotation**: `GetActiveBlackMarket(at)` selects `locations[(floor(at / 86400) % #locations) + 1]`. The server moves the hidden interaction prompt (`blip = false`, `marker = true`) automatically when the day rolls over.
- **Catalog**: Registers and sells `lockpick`, `drill`, `lab_supplies`, `burner_phone`, and `pistol_9mm` into `exports.vimp` inventory (`CanCarry` + atomic refund on failed delivery). Accepts **dirty** money (lower price) or **cash** (clean money, higher price) via `/crime market buy <item> [qty] [dirty|cash]`. Proximity (`crime_bm_radius`, default `5.0 m`) is enforced server-side.

---

## 4. Staged Heist Plans (`plans.txt`)

[`testdata/heist/plans.txt`](../testdata/heist/plans.txt) now includes two Phase 4 crew plans alongside `plan test` (copy beside `heist.txt`; coordinates are TODO pending in-game survey):

- **`Vice Bank`** (`crew 2`): `prep_car` → `prep_item item=drill` → `hack hold=30` → `hit` → `getaway hold=15` → `payout bonus=25000`
- **`Jewellery Store`** (`crew 2`): `prep_item item=lockpick` → `hack hold=20` → `hit` → `getaway hold=10` → `payout bonus=12000`

Added the minigame-free **`hack`** stage type in [`server/src/heist/plan.rs`](../server/src/heist/plan.rs): at least one alive crew member stays within `radius` (default `4 m`) of `at` for `hold` seconds (default `20 s`). Leaving resets progress; starting the stage dispatches police (`police = true` in `heistStageStarted`).

---

## 5. Police Side: Evidence, Fines, and Jail

- **Evidence (`RecordEvidence`)**: Crime events (street-deal alerts, lab raids, turf captures, police-visible heist stages, robberies, fines, jailings) write rows to `crime_evidence` and automatically mirror into `lisan-mdt` (`PostDispatch` + subject `mdt_notes`). On-duty police can also inspect recent rows via `/crime evidence [limit]`.
- **Fines (`/fine <playerId> <amount> <reason>`)**: On-duty police only. Deducts from the suspect's `bank` (falling back to `cash`, or recording unpaid if insufficient), persists in `crime_fines`, and logs an MDT note.
- **Jail (`/jail <playerId> <minutes> <reason>`, `/unjail <playerId>`)**: On-duty police only. Resolves jail cell and release positions from `exports.places:Resolve(jail.placeId)` (`leonida_jail`) if surveyed in `places.json`, falling back to `data/crime.json` `jail.cellCoords` / `releaseCoords`.
  - Teleports the inmate into the cell (exiting any property first) and saves `release_at` in `crime_jail`.
  - **Server-enforced**: `TickJail` teleports inmates back to the cell if they move beyond `jail.radius` (default `30 m`), re-applies active sentences on rejoin, and teleports them to the release coordinates once the timer expires (`crime:jailReleased`).

---

## Commands, Exports, Convars & Tables

| Command | Who | Purpose |
|---|---|---|
| `/crime lab install\|stock\|collect\|status\|raid` | Property owner/key/police | Manage or raid a property drug lab |
| `/crime sell <item> <n>` | Anyone | Sell drug output at street price |
| `/crime turf` / `/crime turf claim <zone>` | Anyone / Crew leader & officers | View turf zones or claim turf dirty money |
| `/crime market` / `/crime market buy <item> [n] [dirty\|cash]` | Anyone near hidden vendor | View or purchase black market items |
| `/crime evidence [n]` | On-duty police | View recent evidence records |
| `/fine <player> <amount> <reason>` | On-duty police | Issue a fine |
| `/jail <player> <minutes> <reason>` / `/unjail <player>` | On-duty police | Sentence or release an inmate |

**Server Exports (`exports['lisan-crime']`)**: `InstallLab`, `StockLab`, `CollectLab`, `GetLab`, `TickLabs`, `RaidLab`, `SellStreet`, `GetTurfAt`, `GetTurf`, `ListTurfs`, `TickTurf`, `ClaimTurfBank`, `GetActiveBlackMarket`, `BuyBlackMarket`, `RecordEvidence`, `GetRecentEvidence`, `IssueFine`, `JailPlayer`, `ReleasePlayer`, `IsJailed`, `TickJail`, `SetCrimeClock`, `SetAlertRoll`.

**Convars**: `crime_tick_seconds` (5), `crime_max_fine` (50000), `crime_max_jail_minutes` (60), `crime_turf_capture_seconds` (0 = use per-zone default), `crime_bm_radius` (5.0), `crime_deal_radius` (5.0).

**SQLite Tables**: `crime_labs`, `crime_turf`, `crime_evidence`, `crime_fines`, `crime_jail`.

**Tests**: `cargo test -p vimp-server crime` and `cargo test -p vimp-server plan` cover drug lab production, black market daily rotation & purchases, street deals & police alerts, warrant-gated raids, gang turf capture/contest/treasury claims, fines, jail escape containment & release timer, and the `hack` heist stage.
