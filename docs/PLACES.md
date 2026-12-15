# Data-Defined Places & In-Game Editor (Phase 0.5)

## Heading units

Use radians for world headings. Zero faces north (+Y), and positive angles turn counterclockwise toward west (-X). A west-facing door has `heading` of about `1.5707963`. Keep `heading_units` set to `"radians"`. The editor, interior catalogue, place exports and client door natives all use these values directly.

Pass a resolved heading unchanged to `TeleportPlayer`, `CreateVehicle` or `exports.vimp:SpawnVehicle`. The server sends the fourth float of `KIND_GOTO` directly to the client's `START_PLAYER_TELEPORT`. Server-side `SetEntityCoords` supplies zero. Door prompts use positions only. [Survey](SURVEY.md) explains the two degree-based JSON formats.

## Place data

One server-side JSON file (`places.json`) defines interior templates, exterior doors, inside spawns, exit doors, and prices. Admins survey locations in game with `/place`, saving immediately on the server and replicating updates live to every connected client over reserved blob kind **27** (`KIND_PLACE`).

- **Server store, editor, prompts & Lua exports:** [`server/src/places.rs`](../server/src/places.rs), [`server/src/lib.rs`](../server/src/lib.rs), [`server/src/main.rs`](../server/src/main.rs)
- **Wire protocol:** [`proto/src/blob.rs`](../proto/src/blob.rs) (`KIND_PLACE = 27`)
- **Client sync, probe & transition:** [`client/interiors.h`](../client/interiors.h), [`client/interiors_game.h`](../client/interiors_game.h), [`client/vimp.cpp`](../client/vimp.cpp)
- **Seed catalogue:** [`data/interiors.json`](../data/interiors.json) (also embedded in `vimp.asi` as an offline fallback only)

---

## 1. Server Place File (`places.json`)

By default, `vimp-server` loads `places.json` beside `server.cfg` (or in the current working directory if `--cfg` is omitted). Override with `--places <path>` or `set vimp_places "path/to/places.json"` in `server.cfg`.

On first run when `places.json` does not exist, the server seeds it from [`data/interiors.json`](../data/interiors.json) (the 2 recorded stores, 9 unverified homes, and 2 unverified garages) and writes `places.json` to disk immediately.

### 1.1 Schema (Aligned with `data/interiors.json` & `lisan-property`)

`places.json` uses the same field names as `data/interiors.json` and adds `exit_door`, `price`, `interior`, and `interior_origin` so `lisan-property` and other resources can read one shared file:

```json
{
  "schema_version": 1,
  "game_build": 1794606036,
  "heading_units": "radians",
  "places": [
    {
      "id": "bayside_apartment",
      "name": "Bayside Apartment",
      "aliases": ["bayside", "apartment", "apt"],
      "kind": "home",
      "confidence": "verified",
      "interior": null,
      "price": 260000,
      "door": {
        "pos": [50.0, 60.0, 5.0],
        "heading": 0.75,
        "door_hash": null,
        "model_key": null
      },
      "interior_spawn": {
        "pos": [100.0, 200.0, 15.0],
        "heading": 1.5
      },
      "exit_door": {
        "pos": [98.0, 200.0, 15.0],
        "heading": -1.5
      },
      "interior_id": 55,
      "interior_name": null,
      "interior_hash": "0xABCD1234",
      "interior_origin": [101.0, 201.0, 15.0],
      "ipls": [],
      "entity_sets": [],
      "styles": [],
      "source": "in_game_editor",
      "notes": ""
    }
  ]
}
```

- **Template references (`interior`)**: A place (or a `lisan-property` entry) can reference an interior template by `id` or `name` via `"interior": "bayside_apartment"`. Both server (`PlaceStore::resolve` / `exports.places:Resolve`) and client (`interiors::Catalogue::resolve`) inherit `interior_spawn`, `exit_door`, `interior_id`, `interior_name`, `interior_hash`, `interior_origin`, `ipls`, and `entity_sets` from the referenced template when omitted on the referencing place.
- **Parser compatibility**: Both server and client accept `"places"` or `"interiors"` as the top-level array key, and accept either `{ "pos": [x,y,z], "heading": h }` or shorthand `[x, y, z, heading]` for `door`, `interior_spawn`/`spawn`, and `exit_door`.
- **Persistence**: Every `/place save` and `/place delete` writes `places.json` immediately using an atomic temp-file + rename write.

---

## 2. Wire Protocol (`KIND_PLACE = 27`)

Reserved blob kind **27** (`docs/ROADMAP.md`, `proto/src/blob.rs`):

| Direction | Body | Meaning |
|---|---|---|
| Client -> Server | *(empty)* | Hello sent on `WELCOME`; tells server this client understands `KIND_PLACE`. Server replies with `PLACE_MSG_SYNC`. |
| Client -> Server | `[1, flags, f32 pos[3], f32 heading, i32 interior_id, u32 interior_hash, f32 origin[3], u16 len, utf8 cmd]` | `PLACE_MSG_CMD`: `/place ...` command line with local script-thread probe readings (`GET_ENTITY_COORDS`, `GET_ENTITY_HEADING`, `GET_INTERIOR_FROM_ENTITY`, `GET_INTERIOR_LOCATION_AND_NAMEHASH`). |
| Server -> Client | `[0, utf8 json...]` | `PLACE_MSG_SYNC`: full `places.json` payload. Replaces the client's in-memory catalogue; the embedded catalogue is used only as an offline fallback before sync. Sent on join and on every save/delete/reload. |
| Server -> Client | `[1, u16 len, utf8 place_id]` | `PLACE_MSG_ENTER`: invokes `interiors_rt::enter(place_id)` on the client. |
| Server -> Client | `[2]` | `PLACE_MSG_EXIT`: invokes `interiors_rt::exit()` on the client. |

`/place ...` sent over plain `KIND_CHAT` is also accepted by the server (using the server's last known player pose when no client probe is attached).

---

## 3. Admin Editor (`/place`)

Access requires either ACE **`command.place`** (e.g. `add_ace group.admin command.place allow` + `add_principal identifier.vimp:<name> group.admin` in `server.cfg`) **or** server `set dev 1`.

| Command | Effect |
|---|---|
| `/place new <name> <kind>` | Starts a draft for `<name>` (`kind`: `home`, `garage`, `business`, `store`, or `public`). If `<name>` already exists (e.g. one of the 9 seeded homes or 2 garages), loads it into the draft and updates its `kind`. |
| `/place edit <name>` | Opens an existing place into the editor draft without changing its `kind`. |
| `/place door` | Records current position + heading (radians) as the exterior `door`. |
| `/place inside` | Records current position + heading as `interior_spawn`, plus client probe results (`GET_INTERIOR_FROM_ENTITY` -> `interior_id`, `GET_INTERIOR_LOCATION_AND_NAMEHASH` -> `interior_hash` and `interior_origin`). |
| `/place exitdoor` | Records current position + heading as the inside `exit_door`. |
| `/place price <n\|none>` | Sets (or clears) the place's dollar price. |
| `/place template <id\|none>` | Links (or clears) an interior template reference by name/id (`interior` field). |
| `/place save` | Promotes `confidence` (`verified` if door+inside+hash, `recorded_in_game` if door+inside, `partial_recorded` if one point), persists `places.json` immediately, clears edit markers, rebuilds door prompts, and broadcasts `KIND_PLACE` + `KIND_PROMPT` sync to all players. |
| `/place cancel` | Discards the active edit draft and removes temporary edit markers. |
| `/place list` | Lists places with coordinate flags (`D` door, `I` inside/template, `E` exit) and prices. |
| `/place goto <name>` | Teleports the admin to the place's `door` (or `interior_spawn` if no door) via `KIND_GOTO`. |
| `/place delete <name>` | Deletes the place, persists `places.json` immediately, removes its door prompts, and broadcasts sync. |

**Edit markers**: While editing, each recorded point (`door`, `inside`, `exitdoor`) creates a per-player marker + map blip (`[Edit] <name>: Door|Inside|Exit Door`) through the `prompts` subsystem (`KIND_PROMPT` 25), visible only to the editing admin and cleared automatically on `/place save`, `/place cancel`, or disconnect.

---

## 4. Map Door Prompts & Property Resource Hooks

Every place with `door.pos` automatically gets a server-authoritative prompt (bucket `0`, `radius = 2.0 m`, `hold = 0.6 s`, ground marker on):

- Prompt text: **`Enter <name>`** (shown by the client as **`HOLD TRIANGLE  Enter <name>`** on pad or **`HOLD E  Enter <name>`** on keyboard).
- When a player finishes the hold, the server verifies distance (`<= radius`) and fires the server Lua event:
  ```lua
  AddEventHandler('place:enterRequested', function(placeId, playerId, placeName)
      -- Hooked by lisan-property (check ownership/keys/warrant, set bucket, then call exports.places:Enter)
      exports.places:Enter(playerId, placeId)
  end)
  ```
- **Default behavior with no handler**: If no server resource registered a handler for `place:enterRequested`, a place with `kind == "public"` enters immediately via `PLACE_MSG_ENTER` (running the client's `interiors_rt::enter()`). Non-public places (`home`, `garage`, `business`, `store`) do not auto-enter without a handler.
- Places with `exit_door.pos` also get an **`Exit <name>`** prompt firing `place:exitRequested(placeId, playerId, placeName)` (with default `PLACE_MSG_EXIT` when unhandled).

### Server Lua Exports (`exports.places`)

Available to all server resources (no extra `ensure` required):

| Export | Returns |
|---|---|
| `exports.places:List()` | Array of all place tables matching `places.json`. |
| `exports.places:Get(idOrName)` | Single place table (by id, name, alias, or unique prefix), or `nil`. |
| `exports.places:Resolve(idOrName)` | Resolved place table with `interior` template fields inherited, or `nil`. |
| `exports.places:FilePath()` | Server path to `places.json`. |
| `exports.places:Enter(playerId, idOrName)` | Sends `PLACE_MSG_ENTER` (or `KIND_GOTO` fallback) to `playerId`; returns `bool`. |
| `exports.places:Exit(playerId)` | Sends `PLACE_MSG_EXIT` to `playerId`; returns `bool`. |
| `exports.places:Reload()` | Reloads `places.json` from disk, rebuilds door prompts, and resyncs all clients. |

---

## 5. Door-System RE Update (Build `1794606036`)

Static inspection of [`vicehook/data/natives-1794606036.json`](../vicehook/data/natives-1794606036.json) across the `0x3CCD500..0x3CD7500` C++-sorted handler region confirms the five named door natives from [`docs/INTERIORS.md`](INTERIORS.md) and narrows the unnamed RVA brackets for `ViceTrace` verification:

| Cluster | Anchor(s) | Candidate Hash(es) & VM Signatures | Status |
|---|---|---|---|
| `CLEAR_DOOR_*` | `_DOOR_SYSTEM_CLEAR_FORCED_OPEN_PLAYER` (`0x3CCE4E0`, guide) | `0x3CCE530` `_0xEBBF995F42C62BAA` `(any)->void` | **Uncorroborated — uncalled** |
| `DOOR_SYSTEM_*` | `DOOR_SYSTEM_GET_IS_PHYSICS_LOADED` (`0x3CD02B0`, corroborated) | `0x3CD0310` `_0xF14DCB878CEA7BD8` `(int,int)->bool`; `0x3CD0370` `_0xCCD4E15ECC8E3A8D` `(int)->void` | **Uncorroborated — uncalled** |
| `GET_DOOR_*` | `_DOOR_SYSTEM_CHECK_ACTION_FLAG` (`0x3CD1970`, guide) | `0x3CD19D0` `_0xC4502554656C40E2` `(any)->int` (state); `0x3CD1A40` `_0x1A2EA62463046E17` `(any)->float` (open ratio); `0x3CD1BB0`/`0x3CD1C10` `(any)->float` (auto dist/rate); `0x3CD1CC0` `_0x884A4CF4F8B77332` `(any)->entity` | **Uncorroborated — uncalled** |
| `IS_DOOR_*` | `IS_DOOR_CLOSED` (`0x3CD3FE0`, corroborated) | `0x3CD3F80` `_0xABB2FEE2751F2952` `(int)->bool` (sits immediately before `IS_DOOR_CLOSED`); `0x3CD4040` `_0x53E6C6D4AD58F0D5` `(any,float)->bool` (sits immediately after `IS_DOOR_CLOSED`) | **Uncorroborated — uncalled** |
| `REMOVE_DOOR_*` | Between `REGISTER_*` (`0x3CD5830`) and `REMOVE_PED_DEFENSIVE_AREA` (`0x3CD5DF0`) | `0x3CD5910` `_0xD9EA3C9383EA2D5F` `(any)->void` (or `0x3CD5B90`/`0x3CD5BE0` `(int)->void`) — candidate for `REMOVE_DOOR_FROM_SYSTEM` | **Uncorroborated — uncalled** |
| `SET_DOOR_*` | Between `_SET_CAM_DOF_PARAMS` (`0x3CD6B10`) and `SET_GAMEPLAY_CAM_SHAKE_AMPLITUDE` (`0x3CD74B0`) | Dense 14-entry `(any doorHash, ...)->void` block (`0x3CD6B60..0x3CD7050`): `0x3CD6B60` `_0xC3A458699A45079D` `(any,int)->void`; `0x3CD6C60` `_0xC42EE9A73E81C1EC` `(any,int,int)->void`; `0x3CD6D00` `_0xDD9AF6E8DA22B212` `(any,float)->void`; `0x3CD6E50`/`0x3CD6F20`/`0x3CD6F80` `(any,float,bool,int)->void` and `0x3CD6EB0`/`0x3CD6FE0` `(any,float,bool,vector3,int)->void` (open-ratio / latch / spring / hold-open family) | **Uncorroborated — uncalled** |

Without binary disassembly or an in-game `ViceTrace` session, none of these unnamed hashes can be promoted to corroborated status. **All remain uncalled**; client door locking continues to use the safe logical `DoorBook` + physical `GET_CLOSEST_OBJECT_OF_TYPE` + `FREEZE_ENTITY_POSITION` fallback documented in [`docs/INTERIORS.md`](INTERIORS.md).

---

## 6. In-Game Survey & Test Checklist

1. Start `vimp-server --cfg server.cfg` with `set dev 1` (or `add_ace group.admin command.place allow` + `add_principal identifier.vimp:<you> group.admin`). Confirm `places.json` is seeded beside `server.cfg` and `vimp.log` reports `places: synced 13 entries (...) from server over KIND_PLACE (27)`.
2. Walk to an exterior door (e.g. Keys Trailer or any public spot) and run:
   - `/place new keys_trailer home` (or `/place new test_cafe public` to test public auto-enter)
   - `/place door` — confirm a ground marker + blip appears at your feet.
   - Walk/noclip inside and run `/place inside` — confirm chat reports non-zero `interior_id` and `interior_hash`, and a second marker appears.
   - Stand at the inside exit threshold and run `/place exitdoor`.
   - `/place price 45000`
   - `/place save` — confirm `places.json` updates on disk, edit markers disappear, and the permanent `Enter ...` prompt appears at the outside door.
3. Walk up to a `kind=public` door and hold **Triangle** (or **E**): confirm smooth fade -> interior pin -> spawn inside (`interiors_rt::enter()`), and hold **Triangle** at the inside exit door to return outside.
4. Test `/place goto <name>`, `/place list`, and `/place delete <name>`, verifying a second connected client sees the live prompt and catalogue update without reconnecting.
5. Verify a non-admin player (with `dev` off) receives `Permission denied` on `/place`.
