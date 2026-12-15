# Garages and vehicles (`lisan-garages`)

Owned garages whose bays show your saved cars, a parking lot for cars that are not yours, the dealership with test
drives, the customs shop, impound and insurance. Built-in resource at `server/builtin/lisan-garages`; Phase 2 of
[ROADMAP.md](ROADMAP.md) (server core). The cars are the server's saved vehicles ([VEHICLES.md](VEHICLES.md)); garages
are lisan-property places of kind `garage` ([PROPERTY.md](PROPERTY.md)).

```cfg
set vimp_db "server.sqlite"
ensure lisan-jobs      # optional: impound needs on-duty police (lisan-mdt)
ensure lisan-mdt       # optional: the Vehicles tab
ensure lisan-phone     # optional: the Garage app
ensure lisan-property  # garages to own
ensure prompts         # optional: prompts at surveyed places
ensure lisan-garages
```

Without `vimp_db` nothing can be bought (the bank is closed) and cars last only for the session.

## Where a car is

The vehicles system knows whether a car is stored, out or impounded. This resource keeps one row per car
(`garage_vehicles`) with what that does not know, and shows each car as one of:

| State | Meaning |
|---|---|
| `garage` | In a bay of one of your garages (stored; while you are inside, it stands in its bay) |
| `storage` | Stored, in no garage (bought without a free bay, its garage sold, released from impound) |
| `out` | In the world |
| `impounded` | At the impound lot, waiting for its fee |
| `destroyed` | A wreck; claimable if it was insured when destroyed |

Test drive cars and stolen cars taken out of a lot are saved cars too, but temporary: they are never listed as yours.

## Owned garages

A garage has `bays` (`garages.json`, per lisan-property id; `defaults` for any other garage), upgrades add
`upgradeBays` for `upgradePrice` up to `maxBays`. Upgrades belong to the owner; when the garage is sold, taken back or
transferred they are gone and its cars move to storage (their owner keeps them).

- **Drive in**: drive your car to the garage door and `/garage store [garage]`: it is stored in the first free bay of
  that garage (or of your nearest garage with one). Only the owner stores; a car that is not a saved car is refused
  (use a lot), so is one on a test drive.
- **Inside**: `/property enter <garage>` as its owner and your cars there are spawned in their bays (real saved cars,
  in the garage's routing bucket, never copies). Leave (`/property exit`) at the wheel of one and it goes out into the
  world at the garage's exit; the others go back to storage. On foot, `/garage out [car]` leaves with that car (or
  none). Bays without surveyed points stand in a row 4 m apart beside the garage spawn, door or you.
- **Delivery**: `/garage deliver <car> [garage]` (or the phone) brings a stored car, or one that is out with nobody in
  it, to your nearest garage with a free bay for `garage_delivery_fee`.

## Parking lot (cars that are not yours)

`/garage park [lot]` at the wheel of a car that is not a saved car (stolen, found) parks it in a lot for the lot's
`price`: the server reads its model and paint from what the game syncs (preset, primary, secondary), gives it a plate,
and the client deletes it from the world (`client/main.lua`). Each player has `bays` spots per lot. Boats, helicopters
and planes (`lotRefuseClasses`, by the dealership's class of the model) are refused; a model the dealership does not
list is accepted. `/garage lot` lists them; `/garage unpark <n>` at the lot brings it back as it went in, repaired, as a
temporary car: parked again it goes back to the lot; left anywhere else (its driver leaves, the server restarts) it
returns to the lot by itself. It never becomes one of your vehicles. Police can seize it (impound deletes it).

## Dealership

`dealership.json`: id, name, class, price, model (the game's 64-bit key as a hex string, or null while not surveyed),
optional `premium` and `deposit`. The four `verified` entries are models seen in the game's own vehicle pool (their
names are unknown); every other name is a guess from the series, **unverified** for GTA VI and listed but not for sale
until its key is surveyed. `/dealer list`, `/dealer buy <car>`: the bank pays, the car is saved to the buyer (owners
always have its keys), gets a random plate and goes into the nearest garage with a free bay, else storage (or out at
`dealership.delivery` once surveyed). At most `garage_max_vehicles` per account.

**Test drive**: `/dealer test <car>` takes `deposit` (or `garage_testdrive_deposit`), brings a temporary car round
(`dealership.testDrive`, else beside you) for `garage_testdrive_seconds`. Time up or `/dealer end`: the car is deleted,
you are put back at the showroom (or where you started) and the deposit returned, unless the car was wrecked. Leaving
the server mid-drive deletes the car; the deposit is paid back when you next join.

## Customs shop

At a shop (`shops`, anywhere while none is surveyed), at the wheel of your car: `/garage paint <0xprimary> [0xsecondary]
[0xpreset]` or `/garage paint <name>` from `shopCatalog.paints`, `/garage plate <text>` (1 to 8 letters, digits or
spaces, unique), `/garage mod <name>` from `shopCatalog.mods`, `/garage repair`. Each is paid from the bank and written
to the saved car; the owner's game applies paint and parts as it does for any saved car.

Build 1794606036 has no named `SET_VEHICLE_MOD`, no plate-text pair and `SET_VEHICLE_MOD_KIT` is only inferred, so:
paint uses the existing paint path (preset and colour items, [VEHICLES.md](VEHICLES.md)); the plate is script metadata
(not lettered on the mesh); mods use the saved slot and item pairs, and the catalogue is empty until slots and items are
surveyed (**unverified**). Colour names have no known item hashes yet either: the client log line `look: our car` shows a
car's preset and colours.

## Impound

On-duty police (lisan-mdt access): `/impound [plate] [fee] [reason]` (no plate: the nearest saved car within
`garage_impound_radius` m; `near` also works) or the MDT's Vehicles tab. Fee 0 to `garage_impound_max_fee`, default
`garage_impound_fee`. An owned car leaves the world and waits at the impound lot; the owner is told (chat and phone).
`/garage release <car>` (or the phone) pays the fee: at the impound lot (once surveyed) the car is brought out, elsewhere
it goes to the nearest garage or storage. Cars that are not saved cars cannot be impounded by the server.

A car that was out when the server stopped comes back impounded (VEHICLES.md); with no fee or wreck on file it is
released for free when its owner joins.

## Insurance and wrecks

`/garage insure <car> [off]`: the weekly premium (`premium`, else `garage_insurance_bp` of the car's value, at least
`garage_insurance_min`) is paid now for the first week. Billing (`garage_billing_seconds`) charges each later week with a
request id per car and week, so a retry never charges twice. Economy natives need an online player: an owner who is away
is charged through `RemoveAccountMoney(account, wallet, amount, request, cb)` when the server has it (the businesses work
adds an account-keyed debit), otherwise the week is missed; after `garage_insurance_max_missed` missed weeks the
insurance lapses.

An out car whose engine health reaches `garage_destroyed_health` is a wreck (checked every 2 s): it leaves the world as
`destroyed`. Insured at that moment, `/garage claim <car>` pays the deductible (`garage_insurance_deductible_bp` of the
value, at least `garage_insurance_deductible_min`) and the car comes back repaired. Not insured: `/garage scrap <car>`
gives it up. A wrecked test drive car or lot car is simply gone. `/garage wreck <car>` (dev 1) makes a wreck for tests.

## Places: `garages.json`

Edited without code (`garage_file` names another file). Points are `[x, y, z, heading in degrees]` or null. **Every
point is TODO**: while one is null the place works from anywhere (as lisan-property does with unknown doors). Garage doors
come from lisan-property's `properties.json`.

| Key | |
|---|---|
| `defaults`, `garages.<id>` | `bays`, `maxBays`, `upgradeBays`, `upgradePrice`, `bayPoints` (one point per bay), `exit` |
| `lots[]` | `id`, `name`, `area`, `entry`, `exit`, `price` (per parking), `bays` (spots per player) |
| `lotRefuseClasses` | Dealership classes a lot refuses (default boat, helicopter, plane) |
| `impound` | `name`, `entry`, `exit` |
| `dealership` | `name`, `showroom`, `testDrive`, `delivery` |
| `shops[]` | `id`, `name`, `entry` |
| `shopCatalog` | `paint`, `plate`, `repair` prices; `paints` (`name`, `primary`, `secondary` hex, `price`); `mods` (`name`, `slot`, `item` hex, `price`) |

Surveyed places get a server prompt (`prompts` resource) for the lots, showroom and shops.

## Commands

| Command | |
|---|---|
| `/garage list` | Your vehicles and garages |
| `/garage store [garage]`, `/garage out [car]`, `/garage deliver <car> [garage]`, `/garage upgrade <garage>` | Garages |
| `/garage park [lot]`, `/garage lot`, `/garage unpark <n>` | Lots |
| `/garage insure <car> [off]`, `/garage claim <car>`, `/garage release <car>`, `/garage scrap <car>` | Insurance, impound |
| `/garage paint\|plate\|mod <...>`, `/garage repair` | Customs |
| `/dealer [list]`, `/dealer buy\|test <car>`, `/dealer end` | Dealership |
| `/impound [plate\|near] [fee] [reason]` | Police |

## Exports (server)

| Export | |
|---|---|
| `ListPlayerVehicles(player)`, `GetVehicleState(id)`, `ListLot(player)`, `GetDealership()`, `GetCapacity(garage, account)` | Views |
| `StoreInGarage(player, garage?, cb)`, `ChooseDriveOut(player, id)`, `Deliver(player, id, garage?, cb)`, `UpgradeGarage(player, garage, cb)` | Garages |
| `BuyVehicle(player, car, cb)`, `StartTestDrive(player, car, cb)`, `EndTestDrive(player, reason)` | Dealership |
| `ParkUnowned(player, lot?, cb)`, `Unpark(player, lotCar, cb)` | Lots |
| `Customize(player, id?, what, args, cb)` | Customs |
| `Impound(officer, plate-or-id?, fee?, reason?)`, `ReleaseImpound(player, id, cb)`, `PoliceCall(src, method, args, cb)` | Impound (MDT) |
| `SetInsured(player, id, on, cb)`, `ClaimInsurance(player, id, cb)`, `DestroyVehicle(id)`, `Scrap(player, id)`, `RunInsuranceBilling(at?)` | Insurance |
| `PhoneCall(src, method, args, cb)` | The phone's `garage.*` calls |
| `ParseGarageData(text)`, `ParseDealership(text)`, `SetDealershipText(text)`, `ReloadState(cb)`, `SetGarageClock(t)`, `Reconcile(player)`, `Watch()` | Tests and admins |

Callbacks are `cb(ok, err, extra)`. Events (server, `AddEventHandler`): `garageVehicleStored(player, id, garage)`,
`garageVehicleOut(player, id, garage)`, `garageVehicleBought(player, id, car, price)`,
`garageTestDriveStarted(player, id, car)`, `garageTestDriveEnded(player, id, reason, depositBack)`,
`garageLotParked(player, lotCar, lot)`, `garageLotRetrieved(player, lotCar, id)`, `garageVehicleCustomized(player, id, what)`,
`garageVehicleImpounded(id, owner, fee, officer)`, `garageVehicleReleased(id, owner)`,
`garageVehicleDestroyed(id, owner, insured)`, `garageInsuranceClaimed(id, owner)`.

## Convars

| Convar | Default | |
|---|---|---|
| `garage_max_vehicles` | 20 | Owned vehicles per account |
| `garage_delivery_fee` | 500 | |
| `garage_store_radius` | 25 | Metres from a surveyed garage door to store |
| `garage_place_radius` | 15 | Metres from a surveyed lot, showroom, shop or impound lot |
| `garage_testdrive_seconds`, `garage_testdrive_deposit` | 120, 1000 | |
| `garage_impound_fee`, `garage_impound_max_fee`, `garage_impound_radius` | 1500, 25000, 10 | |
| `garage_insurance_bp`, `garage_insurance_min` | 100, 150 | Weekly premium: basis points of the value, at least |
| `garage_insurance_deductible_bp`, `garage_insurance_deductible_min` | 1000, 500 | |
| `garage_insurance_max_missed` | 2 | Missed weeks before the insurance lapses |
| `garage_week_minutes` | 336 | Real minutes in an in-game week |
| `garage_billing_seconds` | 60 | |
| `garage_destroyed_health` | -3500 | Engine health at or below which an out car is a wreck |
| `garage_default_value` | 20000 | Value of a car the dealership does not list |
| `garage_file`, `garage_dealership_file` | `garages.json`, `dealership.json` | |

## Tables

| Table | |
|---|---|
| `garage_vehicles` | Per car: account, kind (`owned`, `test`, `lot`), label, value, garage and bay, lot, impound fee/reason/officer/time, destroyed, insurance |
| `garage_lot` | Parked unowned cars: account, lot, model, plate, preset and colours |
| `garage_upgrades` | Bays bought per garage and owner |
| `garage_claims` | Test drive deposits owed to players who left |

## Engine additions

`server/src/vehicles.rs` gained what a resource needs without the owner (`ImpoundVehicle`, `DeleteVehicle`,
`ListAllVehicles`, `GetVehicleInfo`) and `GetPlayerVehicle`, read every tick from the player's VEHICLE node and the car's
APPEARANCE and paint nodes. The client gained `DeleteVehicle(handle)` for scripts. See [VEHICLES.md](VEHICLES.md).

## Tests

`cargo test -p vimp-server garage` (`server/src/garages_tests.rs`, the real economy on an in-memory database with
oxmysql, lisan-property, lisan-jobs and lisan-mdt): bays, capacity and upgrades, delivery and its fee, drive in (refused
when full or not a saved car), cars shown in the bays and driven out, rows read back after a reload; purchase (money,
unsurveyed and unknown models, plate, storage), test drives (deposit back, a second refused, a wreck keeps the deposit);
the lot (paint and plate kept, boats refused, spots per player, repaired on retrieval, parked again, never listed as
yours); impound (police only, fee bounds, release), insurance (premium, weekly billing, offline lapse), wreck and claim,
the MDT lookup and the phone calls. `vehicles::tests` covers impound, delete and `GetPlayerVehicle`.

## Open questions

- Coordinates: every bay, exit, lot, showroom, shop and impound point needs surveying; garage doors wait for
  lisan-property's.
- Model keys: 38 of 42 dealership entries have guessed names and no key. Is the 64-bit key a known hash of the name?
- Boats and aircraft are recognised only through the dealership's class of the model; `IS_THIS_MODEL_A_BOAT` exists on
  the client only, and no heli or plane check is named.
- Parking a stolen car trusts the server's view of the car (synced nodes) but needs the client to delete it; an old
  client without `DeleteVehicle` leaves the car in the world beside its parked copy.
- Offline premiums wait for the account-keyed debit; the name assumed is `RemoveAccountMoney` (to align with the
  businesses work).
- Key holders of a garage cannot store their own cars there, and only the owner's cars are shown inside (the owner's game
  makes them). Should key holders share bays?
- Places live in `garages.json` until the place editor's `places.json` lands; then they should move there.
- Driving out spawns the car at the exit beside you (the server cannot seat you in it).
