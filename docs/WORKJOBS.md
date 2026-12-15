# Legal work and dispatch

Use the same SQLite file for payroll and the economy. Example server.cfg entries follow.

```cfg
set vimp_db "roleplay.sqlite"
ensure lisan-jobs
ensure prompts
ensure lisan-phone
ensure lisan-mdt
ensure lisan-workjobs
```

Start lisan-business and lisan-garages too when installed. The MDT remains police-only. The phone Services app accepts medical and police 911 calls, taxi requests and roadside tow requests. Open Services or select Refresh callouts for your on-duty queue. Select a row or use `/take <call>`. Dispatch sends new call coordinates in chat and posts a log entry to the MDT. A police responder checks in at the marker to close a call. A caller may cancel an open request before boarding or loading. One request per caller, 30 seconds between requests, ten minutes to claim, fifteen minutes to finish.

## Shifts

An administrator uses `/setjob <player> <job> <grade>`. The worker uses `/duty`. Payroll stays in lisan-jobs. New grades 0 and 1 are delivery Courier $325 / Trucker $500, tow Operator $350 / Supervisor $525, and ems EMT $450 / Paramedic $625. Taxi and mechanic retain their grades.

Edit [routes.lua](../server/builtin/lisan-workjobs/routes.lua) before live use. **All coordinates and headings are placeholders.** Each job has a desk and a vehicle exit. At the desk use `/workcar <garage id>` for one of your stored vehicles. There is no temporary fleet native. Creating a new vehicle would grant permanent ownership. Workers can drive any synchronized vehicle. Stop, get out and hold E or Triangle at markers. Use `/stopwork` to abandon an assignment. Work is in bucket zero.

| Job | How to work |
| --- | --- |
| taxi | Hold at the depot for a simulated NPC pickup and drop-off. For a phone request only the nearest free on-duty driver gets the offer. Meet the rider, hold at pickup, then board together within 90 seconds. Only shared driving counts. Either party can use `/endfare` after 50 m and 15 seconds. Separating for five seconds ends the ride. The bank fare is $25 plus $0.40 per measured metre, rounded down and capped at $450. NPC routes pay on the passenger leg. Player rides transfer funds from the rider. |
| delivery | Start at the depot and complete all three stops for $300. For a business order take the call, collect at the depot, then deliver to its counter. |
| tow | A caller stands next to their owned car. Police near a car can use `/toworder <owner player> <garage id> [illegal]`. The operator checks in at the empty car, then drives back to the yard for $150. Roadside work stores the vehicle. Impound orders require garages. This models loading through storage or impound, without a physical tow attachment. |
| mechanic | Stand with the owner by their car. Use `/quote <owner player> repair <price>` or `/quote <owner player> clean <price>`. After three seconds the owner can accept at the car. Quotes expire after 30 seconds. Charge more than parts ($40 repair, $10 cleaning) up to $450. Repair restores engine health to 1000. Washing uses the owner's local dirt and decal natives. |
| ems | Take a medical call or use `/treat <player>` nearby. Remain within four metres for five seconds and hold at the patient. A living injured patient receives a heal to maximum, with $120 to the medic. Five minutes between paid treatments per patient. No revive or downed state. Verify the injury threshold in routes.lua for your ped model. |

## Integration and limits

- The server samples replicated position, vehicle ID, seat and live health. `GetPlayerStatus(player)` returns net ID (zero on foot), seat and health (nil for dead or missing health). These are replicated observations, not independent physics. Driver samples must be continuous in one car, no more than three seconds apart and within 60 m/s plus three metres of tolerance. Route legs require 75% of direct distance, at least 30 m, and at least ten seconds or direct distance divided by 50 m/s, whichever is longer.
- Six reservations and $1,800 gross per worker account in a rolling ten minutes. Failed payments consume capacity. Dispatch, rate limits and assignments are in memory. Ledger writes have separate request IDs. Mechanic parts are debited before billing, with a compensating refund on failed billing while the mechanic remains online. Service actions and ledger writes are separate operations. A disconnect, insufficient rider funds or database failure can leave work unpaid. No automatic retries.
- `businessRestockRequested(order)` uses id, name, cost and counter.x/y/z. Open orders are rediscovered every minute. The business already debits its till when ordering. Only successful `CompleteRestock(order.id, driver)` earns a quarter of prepaid cost rounded up, at most $200, keyed by order ID. Zero-cost orders and orders without a counter are skipped. Allow time for delivery before auto-restock.
- Trusted server resources can call `exports['lisan-workjobs']:RequestTow(ownerPlayer, garageId, reason)`. With garages installed, an empty car stationary within three metres for ten minutes at least 100 m from its online owner is flagged for review every 30 seconds. An operator must still attend. Server-authorized orders use `exports['lisan-garages']:Impound(0, garageId, nil, reason)` for the default fee. Missing impound support leaves the car untouched and pays nothing.
- Offline tests run with `cargo test --workspace --offline`. For an in-game check use two accounts to verify marker placement, meter and bank balances, wash visibility, EMS maximum health and garage release. Check a second attempt at the same stop or quote pays nothing.
