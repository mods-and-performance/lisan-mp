# One-pass world survey

Use the phase-test config with `set dev 1`, or grant a tester `command.survey` through ACE. Surveying writes server files. Only one player can run a pass at a time. The server checks permission again when it receives a confirmation.

## Walk the queue

- `/survey` or `/survey list` lists pending points by area with counts. `/survey status` gives counts, skips and the current instruction. Unverified furniture is a separate group at the end.
- `/survey next` starts or repeats the current instruction. Travel there yourself. For a door stand on the threshold, for a spawn face the intended direction and for a parking bay stand at its center. For polygon zones walk the corners in perimeter order.
- Stand still on foot and hold **Triangle** on a PS5 pad or **E** for 0.85 seconds. Wait for **Saved**. The next prompt appears after you move away. Use `/survey confirm` for a coincident point or to record without the pad.
- `/survey skip` leaves that item pending and advances. `/survey stop` or disconnecting releases the pass. Starting again revisits skipped items. Successful saves survive restarts.

## Where the data goes

| Work | Destination |
| --- | --- |
| Interior templates, exterior doors, inside spawns and exits | The configured live `places.json`, seeded from the interior catalogue. Place and door sync runs immediately. Use [the place editor](PLACES.md) for native interior probes and corrections. |
| Homes, businesses and private garage properties | `lisan-property/properties.json`. Headings here use degrees. Businesses share the door and spawn of their property. |
| Garage bays including upgrades, exits, public lots, impound, shops, showroom, delivery and test drive | `lisan-garages/garages.json`. Headings here use degrees. |
| Dealers, jail, rotating markets and turf | `lisan-crime/data/{crime,blackmarket,turf}.json`. Individual progress flags keep partial surveys resumable until all points are recorded and `coordsTodo` clears. Polygon vertices use XY. |
| Job desks, vehicle spawns, taxi and freight stops | `lisan-workjobs/routes.json`. Unsurveyed stops retain their Lua defaults. |

The server captures the latest player heading in radians. Places, crime (including jail), black markets, turf centres and work routes keep radians. Polygon corners have no heading. Only `properties.json` and `garages.json` store degrees. Their Lua parsers convert back to radians once, including door, spawn, tender, bay and showroom points. A west-facing capture writes 90 in these two files and about 1.5707963 elsewhere. If an earlier survey wrote radians into property points, convert those headings to degrees or resurvey them. Values near zero cannot reliably identify the unit.

The server resolves resource overrides before built-ins. Each save validates the edited JSON, preserves unrelated text, backs up the previous version beside the file as `.json.bak` and renames a temporary file into place. The backup covers **one edit**. Keep a separate copy before a long pass. Review the diff and restart the server to reload resource data. Restore a backup with the server stopped.

## Autoplace (dev)

With `dev=1`, set `autoplace=1` in `vimp.ini` or run **Autoplace world sweep** from the F2 menu. The client teleports an Ambrosia grid, collects door-like objects and map blips into `autoplace_candidates.json`, then `cargo run -p vimp-server --bin autoplace_assign -- <resource-root> <candidates.json> [places.json]` maps remaining null survey targets using the same atomic backup writes as `/survey`. Hand-seeded coordinates may include `"autoSeeded": true`.

## Furniture

A player pose cannot verify a model. Follow [the props workflow](PROPS.md) to scan, try and label each matching model using its catalogue ID. Skip each reviewed item in the survey. Merge the labels with the existing props tool, then recheck `/survey status`. Vehicle model keys also require independent verification.
