# Roadmap: a world to live in

Owner-approved 2026-12-14. Each phase ends with one in-game test.

## Phase 0: groundwork
1. Placed objects: server-owned props (furniture, safes, TVs), saved in the database and shown to everyone in the same routing bucket (`docs/OBJECTS.md`).
2. Interiors and doors: how this build loads building interiors and opens doors; a catalogue of enterable interiors (`docs/INTERIORS.md`).
3. Prompts and markers: "Hold Triangle to enter" in the game's own style, world markers, a Lua API every feature uses (`docs/PROMPTS.md`).
4. The game's own phone: our apps inside GTA VI's phone instead of a page over the game (research; `docs/GAME-PHONE.md`).
5. Data-defined places: doors, interiors and prices in data files, edited without code.

## Phase 1: completely custom houses
Buy, rent or mortgage through the phone; one copy of the interior per owner (routing buckets); build mode (catalogue, place, rotate, raise, snap with the pad, saved on the server); everything usable (bed: heal and respawn point; fridge; shower; wardrobe: outfits; storage: inventory stash; safe: clean and dirty cash; TV and radio; seats; gym); keys for roommates, crew or a guest list; doorbell; police entry by MDT warrant; open-house parties.

## Phase 2: garages and vehicles
Owned garages showing your cars; a lot for unowned cars; dealership with test drives; customization shop; impound, insurance, towing; boats, planes, helicopters; yachts as floating homes. Server core: `docs/GARAGES.md` (`lisan-garages`).

## Phase 3: businesses
Passive income with upgrades and a safe; fronts that launder dirty money; restock runs, deliveries, hired players; owner open or closed.

## Phase 4: jobs and crime
Taxi, delivery, tow, mechanic, EMS on `/duty`; drug labs in properties, gang turf, bank and jewellery heists, black market; jail, fines, evidence, impound, warrants.

## Phase 5: social and phone
Social feed, camera and gallery, calls over voice, player marketplace, property and business apps; races, parties, crew wars, an events calendar.

## Shared numbers
Blob kinds are reserved to avoid clashes between parallel work: 24 objects, 25 prompts and markers, 26 property, 27 interiors and doors, 28 to 31 free. Check `grep -hoE "pub const KIND_[A-Z_]+: u8 = [0-9]+" proto/src/*.rs` before taking one.
