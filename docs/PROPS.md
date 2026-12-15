# Collect furniture in one session

1. Set `dev=1` in vimp.ini, load the Release plugin and join a private server. Leave the build editor closed. Both tools share its local preview.
2. Type `/props scan auto`. Walk through furnished houses, shops, motel rooms, gyms and offices. Pause two seconds in each room. The radius is 15 m. Use `/props scan 5` for an extra tight scan or `/props scan` for a count. Type `/props stop` when done.
3. Find open space. Use `/props next` to start, then repeat to skip or advance. Try `/props try 1` to restart or `/props try 69A90EE1885248A2` for a full key. Wait for loaded status and inspect the object two metres ahead.
4. For a match, type `/props label seating chair_01a sit` or `/props label seating "Chair 01A" sit`. Use the [catalogue](../server/builtin/lisan-build/data/furniture.json) ID or exact label to preserve price and category. New names get category prices. Use an existing category. Omit use to retain it. Repeat to correct a label before merging. Finish with `/props stop`.
5. From the repo root run `python tools/props_merge.py "C:\path\to\plugin-folder" --dry-run`. Repeat without `--dry-run`, review the catalogue diff and restart lisan-build.

Both CSVs live beside vimp.asi. The harvest appends one row per model per scan with a sample position. Sum count across rows for sightings, including repeat visits. Indices follow first appearance. Only inspected labels unlock items. Direct key previews also qualify.

The type-4 pool follows client/heistrec.cpp. Only streamed objects appear. Zero sizes mean unknown. Room and physics require a matching script reference. Interior ID falls back to coordinates (-1 if unavailable). The frozen query is guide-only. The motion column uses IS_ENTITY_STATIC separately. Verify these readings in game.

Offline, ViceHook's spawn notes document only the existing test key. The native catalogue gives function IDs. The building CSV records player state, and no heistrec object log was checked in. None supplies another verified furniture mapping.
