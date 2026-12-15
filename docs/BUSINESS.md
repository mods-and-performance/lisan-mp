# Businesses (`lisan-business`)

Businesses earn money while you are away, launder dirty money, employ other players and keep stock. Built-in resource
at `server/builtin/lisan-business`; Phase 3 of `docs/ROADMAP.md` (server core). It needs no client script.

```cfg
set vimp_db "server.sqlite"
ensure lisan-jobs      # optional: staff clock in with /duty (else /business duty)
ensure lisan-phone     # optional: the Business app
ensure prompts         # optional: "Collect the till" at the counter
ensure lisan-property
ensure lisan-business
```

## A business is a property

A business is a property of kind `business` in lisan-property's `properties.json`: buying, renting, mortgaging, weekly
billing, keys, locks, entering (its own routing bucket), storage and the safe all come from there
([PROPERTY.md](PROPERTY.md)). `businesses.json` (this resource; `business_file` convar names another) references a
property id and adds what makes it a business. The business id is the property id. Chosen over a separate kind of
ownership so there is one owner, one price and one door per place, and the property's rules (one owner, the
per-player limit, eviction) hold for businesses too.

| Field | Meaning |
|---|---|
| `property` | Property id, kind `business` (else the entry is skipped with a console line) |
| `label` | Kind of business, shown with the property's name |
| `income` | Dollars per in-game day into the till |
| `maxStaff`, `wage` | Employees at most; default wage per pay interval |
| `launder` | `{ feeBp, perDay }`: the share kept back (basis points) and the most dirty money washed per day; `null`: no laundering |
| `stock` | `{ max, perDay, unitCost }`; `null`: no stock |
| `upgrades` | Costs: `income1`, `income2`, `safe` |
| `counter` | `[x, y, z]` inside where the owner collects; `null` until surveyed (TODO, all of them) |

Seeded (price and rent come from `properties.json`):

| Business | Price | Income/day | Launder fee, per day | Stock max/day/unit |
|---|---|---|---|---|
| Seafront coffee shop | $25,000 | $900 | 30%, $2,000 | 200 / 40 / $5 |
| Laundromat on Main Street | $60,000 | $1,700 | 15%, $8,000 | 150 / 25 / $8 |
| Roadside diner | $90,000 | $2,500 | 25%, $4,000 | 300 / 60 / $8 |
| Sunshine car wash | $140,000 | $3,700 | 15%, $12,000 | 200 / 40 / $6 |
| Harbour bar | $220,000 | $5,600 | 20%, $10,000 | 400 / 80 / $12 |
| Auto repair shop | $380,000 | $9,200 | 20%, $15,000 | 300 / 50 / $40 |
| Marina boat rentals | $520,000 | $12,000 | 25%, $15,000 | 400 / 80 / $20 |
| Nightclub on the strip | $900,000 | $19,800 | 20%, $40,000 | 600 / 120 / $30 |

## Money: the till is an account

Each business has the economy account `business:<id>` ([ECONOMY.md](ECONOMY.md), "By account"). Its **cash** wallet is
the till; its **dirty** wallet is the money waiting to be laundered. So every dollar is in the ledger under a request id
(all prefixed `lua:14:lisan-business:` by the economy):

| Request id | Ledger |
|---|---|
| `biz:income:<id>:<gen>:<fromDay>:<toDay>` | `business:<id>` +income |
| `biz:launder:<id>:<t>:<n>` | owner's `dirty:` → `dirty:business:<id>` (move) |
| `biz:wash:<id>:<gen>:<t>` | `dirty:business:<id>` −dirty (`launder out`), `business:<id>` +clean (`launder in`); the fee is the difference |
| `biz:collect:<id>:<t>:<n>` | till → owner's cash (at the counter) or bank (phone) |
| `biz:wage:<id>:<gen>:<account>:<period>` | till → employee's bank |
| `biz:restock:<id>:<order>` | till −cost |
| `biz:upgrade:<id>:<gen>:<name>` | owner's bank −cost |
| `biz:close:<id>:<gen>:cash` / `:dirty` | till → old owner's bank; queue → old owner's dirty |

`gen` counts owners of the business, so ids of one owner never collide with the next one's. Ids that name a period
(income days, wage period, upgrade) make a retry pay once.

## Income

Every `business_tick_seconds` the whole in-game days (`business_day_minutes`, 48) since the last payout are paid into
the till: `income × (4 + income1 + income2) / 4` a day; closed, `business_closed_income_bp` of it (half). The till holds
at most `business_till_days` (2) days of **uncollected income** (`business_safe_days`, 4, with the night safe); days past
that earn nothing. Laundered money does not count against the cap, and collecting, wages and restocks lower the income
held. With stock, each day sells `perDay` units; a short shelf earns the empty share (`business_empty_income_bp`, 25%)
plus the rest in proportion to what was there.

The owner collects the whole till: at the counter inside (prompt, or `/business collect` while inside) as cash, or from
the phone or anywhere else to the bank.

## Upgrades

Bought from the owner's bank, once per owner: **income1** +25%, **income2** +25% more (needs income1), **safe** (the
till holds 4 days). A new owner starts without them; a transfer keeps them.

## Laundering

The owner puts dirty money in the queue (`/business launder <id> <n>`, phone) up to `perDay × business_launder_max_days`
(5) waiting. While the business is **open**, the queue is washed at `perDay` a day, spread over the day (each tick washes
what the time since the last wash allows, at most one day's worth at once), and the clean part lands in the till. The
fee is kept back (it leaves the economy). Dirty money from robberies and heists becomes clean income this way.

## Staff

The owner hires an online player by id or name (`/business hire <id> <player> [wage]`, phone), at most `maxStaff`, wage
0 to `business_max_wage` (5000). With lisan-jobs, their job becomes `business:<id>` (registered at runtime, salary 0) and
`/duty` clocks them in; without it, `/business duty <id>`. One job at a time: hiring changes the player's job.

Every `business_pay_minutes` (15) each employee who is online and on duty is paid the wage from the till into their
bank, once per period. If the till is short the employee (and the owner, if online) is told and `businessWageMissed`
fires; nothing is owed later. Let go (`fire`), the job goes back to unemployed (at the next join if they were away).

## Stock and restocking

A business with `stock` starts half full. `/business restock <id> <units>` (phone presets) costs `units × unitCost` from
the till and opens an order: `businessRestockRequested(order)` fires for delivery jobs, which call
`CompleteRestock(order.id)` when the goods arrive. Until delivery jobs exist, an order arrives by itself after
`business_restock_auto_seconds` (600; 0 waits for a delivery). Orders are capped by shelf room including what is on
order.

## Open and closed

`/business open|close <id>` or the phone. Open, anyone may walk in (lisan-property's open house flag, set through
`SetOpenToPublic`) and the full income is earned; laundering only runs while open. A business opens when bought.

## Changing hands

The business follows its property's owner (events and every tick, so also after a restart): when the property is sold,
taken back or transferred, the till goes to the old owner's bank and the laundering queue back to their dirty money (by
account, online or not), staff are let go and open orders cancelled. A sale or eviction resets upgrades and stock; a
transfer keeps them.

## Commands

| Command | |
|---|---|
| `/business list`, `/business info <id>` | All businesses; details (the till for the owner) |
| `/business buy\|rent\|mortgage <id>` | Through lisan-property |
| `/business collect [id]` | Inside: as cash; else to the bank |
| `/business upgrade <id> income1\|income2\|safe` | |
| `/business launder <id> <n>` | Dirty money into the queue |
| `/business open\|close <id>` | |
| `/business staff <id>`, `hire <id> <player> [wage]`, `fire <id> <player>`, `wage <id> <player> <n>` | |
| `/business duty <id>` | Without lisan-jobs |
| `/business restock <id> <units>`, `/business orders [id]` | |
| `/business deliver <order>`, `/business tick`, `/business payroll` | ACE `command.business` or console: testing |

## Exports (server)

| Export | |
|---|---|
| `GetBusiness(id, player?)`, `ListBusinesses(player?)` | As `player` sees it: the till, upgrades, staff, orders for the owner |
| `GetBusinessesOf(player or account)`, `GetEmployer(player)` | Ids owned; where a player works (and on duty) |
| `GetTill(id)`, `GetWashing(id)`, `DailyIncome(id)`, `TillCap(id)`, `IsOpen(id)`, `GetStaff(id)` | |
| `BusinessAccount(id)`, `BusinessJob(id)` | `business:<id>` (economy account; lisan-jobs job) |
| `Collect(player, id, 'counter'\|'bank', cb)`, `BuyUpgrade(player, id, name, cb)`, `LaunderDeposit(player, id, n, cb)` | `cb(ok, err, ...)` |
| `SetOpen(player, id, on)`, `Hire(player, id, target, wage?)`, `Fire(player, id, who)`, `SetWage(player, id, who, n)`, `ToggleDuty(player, id)` | `ok, err` |
| `Restock(player, id, units, cb)`, `CompleteRestock(orderId, by?)`, `GetRestockOrders(id?)` | For delivery jobs |
| `PhoneCall(src, method, args, cb)` | The phone's `business.*` calls |
| `RunBusinessTick(at?)`, `RunBusinessPayroll(at?)`, `SetBusinessClock(t)`, `ParseBusinessList(text, kindOf)` | Tests and admins |

Events (server, `AddEventHandler`): `businessOwnerChanged(id, from, to)`, `businessIncome(id, amount, till)`,
`businessCollected(id, account, amount, wallet)`, `businessUpgraded(id, name)`, `businessLaunderDeposited(id, account, n)`,
`businessLaundered(id, dirty, clean, fee)`, `businessHired(id, account, wage)`, `businessFired(id, account)`,
`businessWagePaid(id, account, wage)`, `businessWageMissed(id, account, wage)`, `businessRestockRequested(order)`,
`businessRestockDelivered(order, by)`, `businessOpenChanged(id, open)`. An order is `{ id, business, name, area, units,
cost, orderedAt, counter }`.

Net event `lisan-business:collect` is the counter prompt's (the server checks the range and that the player owns it).

## Convars

| Convar | Default | |
|---|---|---|
| `business_day_minutes` | 48 | Real minutes in an in-game day |
| `business_tick_seconds` | 60 | Income, laundering and deliveries |
| `business_till_days`, `business_safe_days` | 2, 4 | Days of income the till holds |
| `business_closed_income_bp` | 5000 | Income while closed |
| `business_empty_income_bp` | 2500 | Income with an empty shelf |
| `business_launder_max_days` | 5 | Days of laundering that may wait |
| `business_pay_minutes` | 15 | Wage period |
| `business_max_wage` | 5000 | |
| `business_restock_auto_seconds` | 600 | Auto-delivery; 0: only delivery jobs |
| `business_file` | `businesses.json` | |

## Tables

`business_state` (owner, generation, upgrades, stock, income held, paid-through and last-wash times),
`business_staff` (account, name, wage), `business_restock` (orders: `paying`, `ordered`, `delivered`, `failed`,
`cancelled`). Money is in the economy's `accounts` and `ledger`.

## Tests

`cargo test -p vimp-server business` (in `server/src/script.rs`): income per day and the two-day cap, upgrades (order,
owner only, once), collect at the counter and to the bank, stock running short, closed income, restock orders (room,
event, delivery, a till that cannot pay); laundering rate and fee, the queue cap, the ledger rows, income capped apart
from laundered money, hiring with lisan-jobs, `/duty`, wages paid once a period, a till that cannot pay, a sale paying
the queue back and letting staff go; definitions and account-keyed money. `property_rent_charges_weekly_and_evicts_after_missed_payments`
covers offline billing; `move_crosses_wallets_atomically_and_rejects_the_same_key` the new economy move.

## Open questions

- Coordinates: doors, spawns and counters need surveying in game; until then the counter prompt is not placed.
- Restock deliveries: auto-delivered after 10 minutes until delivery jobs (Phase 4) call `CompleteRestock`. The order
  carries the counter, not the door (lisan-property does not export door coordinates yet).
- Should staff on duty raise income (a served shop sells more)? Now they cost wages only.
- Wages missed for an empty till are not owed later. Should they accrue as a debt?
- Laundering can be started from the phone anywhere; should it require being at the business with the cash?
- The fee of laundering leaves the economy; should part of it go to someone (a fixer NPC, the server)?
- A player has one job: working at a business replaces police or taxi. Multiple jobs would need lisan-jobs changes.
