# Property (`lisan-property`)

Homes, yachts (floating homes), garages, marinas, hangars, helipads and businesses to buy, rent or mortgage, each with
its own copy of the interior (a routing bucket), keys, a guest list, a doorbell, storage and a safe. Built-in resource
at `server/builtin/lisan-property`; Phase 1 & Phase 2 of `docs/ROADMAP.md` (server core). It needs no client script:
teleports use the server's `/tp` path and messages go to chat and the phone.

```cfg
set vimp_db "server.sqlite"
ensure lisan-jobs     # optional: police entry needs lisan-mdt, which needs lisan-jobs
ensure lisan-mdt      # optional
ensure lisan-phone    # optional: the Homes app
ensure lisan-property
```

`oxmysql` starts automatically. Without `vimp_db` nothing can be bought (the bank is closed).

## Places: `properties.json`

Edited without code; read at resource start (`property_file` convar names another file in the resource).

| Field | Meaning |
|---|---|
| `id` | Letters, digits, `-` and `_`. Stable: ownership rows use it |
| `name`, `area` | Shown in chat and on the phone |
| `kind` | `home`, `yacht`, `garage`, `marina`, `hangar`, `helipad` or `business` |
| `interior` | Name in the interiors/places catalogue (`docs/PLACES.md`, `docs/INTERIORS.md`). Resolved via `exports.places:Resolve` |
| `place` | Optional explicit place id in `places.json` (defaults to matching `id`, `id` with `_`, then `interior`) |
| `door` | `[x, y, z, heading in degrees]` outside the door, or `null` to inherit from `places.json` |
| `spawn` | `[x, y, z, heading in degrees]` inside, or `null` to inherit `interior_spawn` from `places.json` |
| `price` | Dollars, at least 1 |
| `rent` | Dollars per in-game week; 0 means not for rent |
| `maxKeys` | Spare keys beside the owner |
| `storageSlots` | The storage size the place advertises (see open questions) |
| `tender`, `tenderModel`, `tenderSpawn` | Optional (yachts): dealership boat id (default `dinghy`), optional 64-bit hex model key override, and `[x, y, z, heading in degrees]` water spawn point (`null` until surveyed) |

Bad entries are skipped with a line in the console. Seeded: ten homes from a trailer in the Keys ($45,000) to a
penthouse ($2,500,000), two yachts (`vc-yacht-bay`, `keys-superyacht`), two garages, two marinas (`keys-marina`,
`vc-marina`), two hangars (`gellhorn-hangar`, `vc-hangar`), two helipads (`keys-helipad`, `vc-helipad`), and eight
businesses (`lisan-business` adds income, staff and the rest to those, [BUSINESS.md](BUSINESS.md); `lisan-garages` adds
vehicle storage bays and class rules to garages, marinas, hangars and helipads, [GARAGES.md](GARAGES.md)). For a
business, the open house flag is its open sign. **Every door and spawn is TODO**: survey them in game with `/place`.
While a door is unknown, `/property enter` leaves you where you stand and only moves you into the property's world.

## Owning

| How | Pays now | Then |
|---|---|---|
| Buy | the price, from the bank | nothing |
| Rent | one week's rent | the rent each week |
| Mortgage | `property_mortgage_down_bp` of the price | `(price - down) × (1 + interest)` in `property_mortgage_weeks` equal instalments; paid off, it becomes owned |

One owner per place, at most `property_max_per_player` places per account. Every acquisition charges the bank with a
ledger request id `prop:<mode>:<id>:<generation>:<account>` (`generation` counts how often the place changed hands), so
a retry after an uncertain answer is a duplicate, never a second charge. Memory decides at once (a place in the middle of
a payment refuses a second buyer) and the database follows.

**Billing** runs every `property_billing_seconds`. For each rented or mortgaged place whose paid week has ended, the
oldest unpaid week is charged to the owner's bank **by account** (`RemoveAccountMoney`, `docs/ECONOMY.md`), online or
away, with a request id per week, so retries are safe. Success moves the paid date a week on; failure counts the weeks
unpaid. At `property_max_missed` weeks unpaid that the bank could not cover, the place is taken back (evicted or
repossessed). Owners who are online are told in chat.

**Sell back** (owned or mortgaged): `property_sellback_bp` of the price, less what is still owed, to the bank. Refused
if the mortgage owed is more than that. **End tenancy**: the rent stops; no refund for the week paid. **Transfer**: a
fully owned place to another online player, with the safe empty; keys, guests and settings are cleared.

When a place goes back to the market everyone inside is put out, keys, guests and settings are cleared, the safe's money
is paid to the old owner by account (online or not; a payment that fails stays in `property_claims` and is paid when
they next join), and the stash stays with that
owner's generation (a new owner gets a fresh one).

## Instances and places doors

Each held place has one routing bucket, allocated by the server (`AllocateRoutingBucket('property:<id>')`, 1000 and
up, never one another resource holds or anyone stands in) with no crowd (population off, lockdown `relaxed`). Entering
remembers your bucket, moves you into the place's (owner and visitors share it) and enters the place's inside spawn via
`exports.places:Enter` (the client `interiors_rt::enter` path so the interior loads and pins, with `/tp` fallback when
no place interior spawn exists); exiting returns you to the bucket you came from and back to the door via
`exports.places:Exit`. The bucket is freed when the place is released.

Door and inside exit prompts from `places.json` (`place:enterRequested` / `place:exitRequested`, plus a bucket-scoped
inside exit prompt when `exit_door` is defined) are handled by `lisan-property`:
- **Allowed** (`CanEnter` or on-duty police with an active MDT warrant): enters the property bucket at the place's inside spawn.
- **Locked / not allowed**: shows `"Locked"` and offers a temporary `"Ring doorbell"` prompt at the door (calling `Ring`).
- **Unowned (for sale)**: shows `"View / Buy <name> $<price>"`, opens the phone Homes app on that property (`lisan-phone:openApp`), and arms a temporary door confirm prompt / `/property confirm` to buy.
- **Distance check**: when a property has a known `door` (from `properties.json` or `places.json`), `Enter`, `Ring`, and door confirm-buy require the player to be within `property_door_radius` metres (default `4.0`).

## Who may enter

In this order: the owner; key holders; the owner's crew when crew access is on (crew id fixed when it is switched on);
the guest list; someone a resident let in (one minute); anyone during an open house; anyone while unlocked. Otherwise
the door is locked. On-duty police (`lisan-mdt` access) may enter a locked place when the **owner** has an active MDT
warrant (`exports['lisan-mdt']:HasActiveWarrant`); residents are told.

The owner and key holders lock and unlock. Only the owner manages keys (up to `maxKeys`), guests (up to 20), open house
and crew access. Ringing the doorbell tells the residents who are online (chat and phone); `/property letin` takes a
visitor who rang in the last minute straight in, or admits them for a minute.

## Yachts as floating homes

Properties of kind `yacht` (`vc-yacht-bay`, `keys-superyacht` in `properties.json`) resolve their boarding `door`,
interior `spawn`, and `exit_door` live from `places.json` via `exports.places:Resolve` (surveyed in game with
`/place new <place_id> yacht`), and work identically to houses for ownership, weekly rent/mortgage billing, routing
buckets, keys, guests, crew access, lock/unlock, doorbell, warrant entry, build mode (`lisan-build`), placed furniture
(`lisan-furniture`), stash, and safe.

Each yacht also has its own **tender boat** (`tender` in `properties.json`, resolved against `lisan-garages`'s
dealership model key or optional `tenderModel`):
- **Retrieve**: the owner or a key holder runs `/property tender [yacht]` (or `RetrieveTender(player, id?)`, or phone
  `homes.tender`) from inside the yacht or within `property_tender_radius` m of its surveyed door/tender spawn. If called
  from inside the yacht's interior bucket, the player exits to bucket `0` automatically and the tender spawns at
  `tenderSpawn` (or beside the yacht's boarding door) as a temporary saved vehicle (`plate = TENDER`).
- **Non-owned lifecycle**: registered via `lisan-garages:RegisterTemporaryVehicle(..., 'tender', ...)` so it never counts
  toward owned vehicle slots, never appears in `ListPlayerVehicles`, and cannot be parked in a lot or garage. Only one
  tender may be active per yacht at a time.
- **Return & cleanup**: `/property tender return [yacht]` (or `ReturnTender`) docks/removes the tender. Selling,
  ending rent, evicting, transferring the yacht, or the launching player disconnecting automatically removes the active
  tender.

## Storage and safe

Both only from inside. The stash is the inventory `stash:property:<id>:<generation>` (`GetStashId`): owner and key
holders deposit and withdraw items (`MoveItem` with a fresh request id). The safe holds clean cash (cash wallet) and dirty
money: owner and key holders deposit, only the owner withdraws. Each move is one SQLite transaction with a receipt in
`property_safe_log`; the balance cannot go below zero (CHECK). A deposit whose booking fails is refunded; a withdrawal
whose payment fails is put back in the safe.

## Commands

`/property` alone prints the list.

| Command | |
|---|---|
| `/property list`, `/property info <id>` | Places, prices, owners |
| `/property buy\|rent\|mortgage <id>` | Acquire |
| `/property sell <id>`, `/property endrent <id>`, `/property transfer <id> <player>` | Let go |
| `/property enter <id>`, `/property exit` | In and out (door teleport, then the bucket) |
| `/property lock\|unlock <id>` | Owner or key holder |
| `/property key\|unkey <id> <player>`, `/property guest\|unguest <id> <player>` | Owner |
| `/property openhouse\|crew <id> on\|off` | Owner |
| `/property keysbuild <id> on\|off` | Owner: key holders may use build mode |
| `/property ring <id>`, `/property letin <id> <player>` | Doorbell |
| `/property store\|take <item> <n>` | Stash of the place you are in |
| `/property safe`, `/property deposit\|withdraw clean\|dirty <n>` | Safe of the place you are in |
| `/property tender [yacht]`, `/property tender return [yacht]` | Launch or return a yacht's tender boat (owner or key holder) |

## Exports (server)

| Export | |
|---|---|
| `GetProperty(id)` | Definition and public state (status, owner name, locked, open house) |
| `ListProperties(player?)` | All places, as `player` sees them (`available`, `owned`, `mine`, `key`) |
| `GetPropertiesOf(player or account)` | Ids owned |
| `IsOwner(player, id)`, `HasKey(player, id)` | Owner; owner or key holder |
| `CanEnter(player, id)` | `ok, how-or-reason` (no warrant check: it is asynchronous) |
| `Enter(player, id, cb?)`, `Exit(player)` | Enter calls `cb(ok, how)` always; also returns the answer (nil while a warrant is checked) |
| `GetBucket(id)`, `GetInside(player)`, `GetPlayersInside(id)` | Instances |
| `GetStashId(id)`, `GetSafe(player, id)`, `StashMove(...)`, `SafeMove(...)` | Storage |
| `Buy`, `Rent`, `Mortgage(player, id, cb)`, `Quote(id, mode)` | `cb(ok, err, property)` |
| `SellBack(player, id, cb)`, `EndRent(player, id, cb)`, `Transfer(player, id, target, cb)` | |
| `GiveKey`, `RemoveKey`, `AddGuest`, `RemoveGuest`, `SetLocked`, `IsLocked`, `SetOpenHouse`, `SetCrewAccess`, `SetKeysBuild`, `IsKeysBuild` | `ok, err` (build setting: owner only) |
| `CanBuild(player, id)`, `GetBuildZone(id)` | Build mode inside the property |
| `Ring(player, id)`, `LetIn(player, id, target)` | Doorbell |
| `RetrieveTender(player, id?, cb?)`, `ReturnTender(player, id?)`, `GetTender(id)` | Yacht tender boat |
| `PhoneCall(src, method, args, cb)` | The phone's `homes.*`, `homes.custom.*` and `homes.tender*` calls |
| `MailboxDeliver(propertyId, entry)`, `GetDisplayName(id)` | Mailbox and custom door name ([HOUSE_CUSTOM.md](HOUSE_CUSTOM.md)) |
| `GetOwnerAccount(id)`, `IsReady()` | The owner's account key; whether owners are loaded |
| `SetOpenToPublic(id, on)` | Open house without an owner check (lisan-business's open sign) |
| `RunBilling(at?)`, `SetPropertyClock(t)`, `BuildAcquireRequestId`, `ParsePropertyList` | Tests and admins |

Events (server, `AddEventHandler`): `propertyBought(player, id, mode)`, `propertyEntered(player, id, how)`,
`propertyExited(player, id)`, `propertyReleased(id, ownerAccount, reason)`, `propertyTransferred(id, from, to)`,
`propertyDoorbell(id, player)`, `propertyTenderRetrieved(player, id, vehicleId)`,
`propertyTenderReturned(player, id, vehicleId)`, `propertyReady()` (owners loaded), `housePartyStarted(propertyId, hostPlayer, meta)`.

## Convars

| Convar | Default | |
|---|---|---|
| `property_week_minutes` | 336 | Real minutes in an in-game week (7 days of 48 minutes) |
| `property_max_missed` | 3 | Weeks unpaid before the place is taken back |
| `property_sellback_bp` | 6000 | Sell-back share of the price, basis points |
| `property_mortgage_down_bp` | 2000 | Down payment |
| `property_mortgage_weeks` | 10 | Instalments |
| `property_mortgage_interest_bp` | 1000 | Interest on the financed part, total |
| `property_max_per_player` | 5 | Places per account |
| `property_billing_seconds` | 60 | How often billing runs |
| `property_door_radius` | 4.0 | Max distance (m) from a known door for `Enter`, `Ring`, and door confirm-buy |
| `property_tender_radius` | 35.0 | Max distance (m) from a known yacht door/tender spawn to launch the tender from outside |
| `property_file` | `properties.json` | Data file in the resource |
| `property_build_radius` | 24 | Build-mode radius around spawn/door (metres, max 50) |

## Tables

| Table | |
|---|---|
| `property_owners` | One row per held place: owner, mode, price, paid-through date, missed weeks, owed, instalment |
| `property_settings` | Generation, locked, open house, crew id (kept after a sale: the generation must keep counting) |
| `property_keys`, `property_guests` | Account and name per place |
| `property_safe`, `property_safe_log` | Safe balances; a receipt per move |
| `property_claims` | Money owed to players who were offline (safe contents of a released place) |

## Tests

`cargo test -p vimp-server property` (in `server/src/script.rs`) and `cargo test -p vimp-server sea_air` (in
`server/src/sea_air_tests.rs`): buying, a second buyer refused, not enough money, bank balance, stable request ids,
buckets (allocated, stable, distinct, freed), keys and their limit, lock, guests, permission refusals, enter and exit
restoring the previous bucket, sell back; weekly rent charged, a missed week, rent charged to an offline tenant,
eviction of an offline tenant after three; police entry refused without a warrant and allowed with one; safe deposit and
withdrawal rules and the database balance; yachts as floating homes (`/place` resolution, keys, build mode, furniture,
safe, rent billing, and tender boat launch/return/cleanup). `allocated_buckets_are_stable_distinct_and_teleport_goes_out`
covers the new natives.

## Open questions

- Coordinates: doors and spawns are resolved live from `places.json` (`exports.places:Resolve`), with `/place` surveying in game (`docs/PLACES.md`).
- `storageSlots` is advertised only: the inventory gives every stash 100 kg and has no per-stash size or slot count yet.
- Co-ownership: one owner per place now ("max owners" read as spare keys). Roommates hold keys.
- Old stashes stay in the database after a place changes hands; return them to the old owner, or clear them?
