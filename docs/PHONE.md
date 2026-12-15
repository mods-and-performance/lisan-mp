# Built-in phone (`lisan-phone`)

VI:MP ships a built-in phone resource at `server/builtin/lisan-phone`. Add it from any `resources` folder path with:

```cfg
set vimp_db "server.sqlite"
ensure lisan-phone
```

`oxmysql` starts automatically; `lisan-phone` depends on it for messages and contacts. Economy wallet operations use the same database when `vimp_db` is set (see [ECONOMY.md](ECONOMY.md)).

## In-game controls

| Input | Action |
|---|---|
| `F1` or `/phone` | Toggle phone (same key closes) |
| `Esc` | Close phone and release NUI focus |

The UI sits in the bottom-right of the screen. All assets are bundled in the resource (no external CDNs).

## Apps

### Bank

- Shows **cash**, **bank**, and **dirty** balances (server-authoritative `GetMoney`).
- **Transfer** sends bank money to another **online** player by server ID or name (partial name match if unique enough).
- **Recent activity** reads the economy `ledger` for the `bank:<account>` key (same rows as database-backed transfers).

Transfers run through `TransferMoney` on the server. The page never chooses amounts or targets without server validation (`ValidatePhoneTransfer` export, covered by `cargo test`).

Convar `phone_max_transfer` (default `100000`) caps each phone transfer.

### Messages

Player-to-player SMS stored in SQLite (`phone_messages`). Delivery requires the recipient to be online (account key is resolved from their license or `name:<name>` identity). The recipient gets an on-screen toast; opening the thread marks messages read.

Tap **New** to pick someone from the **Online** list (includes bots with no license). You can also start a chat from Contacts → Online.

### Contacts

Saved per account in `phone_contacts`. Adding a contact resolves an online player by ID or name and stores their economy account key plus your label. **Online** lists everyone else connected; **Add** prefills the form or you can type an ID / unique partial name (same rule as bank transfers).

### Garage

Needs `lisan-garages` started. **Cars** lists your vehicles and where each one is (out, in a garage and bay, storage,
impounded with its fee, destroyed); pick one to deliver it to your nearest garage, insure it or end its insurance, pay an
impound fee or claim a destroyed car on its insurance (press twice to confirm). **Garages** shows the bays used and buys
more; **Lots** lists stolen cars you parked. Arrow keys, Enter and Esc as in Homes. The phone forwards `garage.*` calls to
`exports['lisan-garages']:PhoneCall` ([GARAGES.md](GARAGES.md)).

### Homes

Needs `lisan-property` started (otherwise the app says homes are not available). **Market** lists every place with its price or owner; **Mine** lists what you own, rent or hold a key to. Pick one for its details and actions: buy, rent or mortgage (press twice to confirm), lock or unlock, open house, crew access, give or take keys (picked from the online list), sell back or end a tenancy, ring a doorbell, plus Phase 1 customization (name, interior style, lighting, party, layout templates, doorbell let-in, guest book) — see [HOUSE_CUSTOM.md](HOUSE_CUSTOM.md). Arrow keys and Enter work on both lists; Esc goes back. The phone forwards `homes.*` / `homes.custom.*` calls to `exports['lisan-property']:PhoneCall`, which checks everything on the server ([PROPERTY.md](PROPERTY.md)).

### Business

Needs `lisan-business` started. **Mine** lists the businesses you own or work at; **Market** lists all of them with
their daily income. An owned one shows the till, the income held against its cap, laundering and stock, and offers as
list rows: collect the till to the bank, open or close, each upgrade that can be bought, launder preset amounts of dirty
money ($1,000, $5,000, $20,000, as far as the queue has room), order stock (a day's sales, half the shelf, or fill it),
hire someone from the online list at the default wage, and per employee raise or lower the wage by $50 or let them go.
Money moves ask "Press again". Arrows, Enter and Esc as in Homes. `business.*` calls go to
`exports['lisan-business']:PhoneCall` ([BUSINESS.md](BUSINESS.md)).

## Offline checks and demo data

Run `cargo test --workspace --offline`. The phase-test configuration sets `phone_demo 1`. Leave it unset for normal play. Rosa and Leo answer texts with tips. The welcome post, meetup, and free postcard listing use session-only IDs. The first player to claim the postcard gets an inventory item. Messages and claimed items use normal persistence.

The phone tour starts the phase resources on an empty in-memory database. It checks solo screens before joining the second player, then supplies test money, roles, positions and a vehicle. It dispatches the real network event and verifies the reply recipient, request ID, result and state changes. The NUI check scans methods, callbacks and DOM IDs. Live controller input, map heading, voice and rendering still need in-game testing.

## Phone action inventory

The HTML page posts `close` to release focus or `rpc` with a request ID, method and arguments. The client adds heading for a snapshot and forwards RPCs as `lisan-phone:rpc`. The matching reply contains `ok` and either `data` or `error`. A missing response expires after 15 seconds. Check the resulting state before repeating a purchase or transfer.

The table groups methods by prefix. For example, the Bank row covers `bank.balances`, `bank.history` and `bank.transfer`.

| Screen and prefix | Methods | Server handler and reply use |
|---|---|---|
| Online pickers, `players` | online | Phone returns other players with stable peers and server IDs for messages, contacts, payments, keys and hiring. |
| Messages, `messages` | threads, thread, send | Phone returns peers or ordered messages, marks reads and returns the inserted ID. The page reloads the conversation and resolves photo references. |
| Contacts, `contacts` | list, add, remove | Phone returns saved labels and peers. Changes reload the list. Selecting a contact opens Messages. |
| Bank, `bank` | balances, history, transfer | Phone reads wallets and ledger entries. A transfer returns the new balance and refreshes both views. |
| Calls, `calls` | history, dial, answer, decline, hangup | Social calls returns current state and history. Notifications refresh the answer, decline and hang-up controls. |
| Bayline, `feed` | list, profile, post, like, report, delete | Social community returns posts, photos and counts, optionally filtered by author. Replies use post with a parent ID. Writes refresh the feed. |
| Camera, `gallery` | list, snap, get | Social community returns map coordinates, heading and time. Selecting a photo attaches its ID to the next post or message. |
| Events, `events` | list, create, party, rsvp | Social community returns events and attendance. Schedule, host and RSVP refresh the list. |
| Market, `market` | list, create, act | Social trade handles item and vehicle listings. Reserve, confirm and cancel refresh buyer, seller and handover status. |
| Races, `races` | list, create, act | Social races handles point, publish, join and start. The page reloads course state, entrants, pot and results. |
| Services, `services` | list, taxi, tow, ems, police, take, cancel in the action field | Workjobs Services returns a status message and eligible callouts. Take uses the selected callout ID. |
| Homes, `homes` | list, mine, buy, rent, mortgage, sell, endrent, lock, openhouse, crew, key.give, key.remove, ring | Property PhoneCall returns property rows or an action result. Changes refresh the selected home or return to the list after sale or move-out. |
| Homes, `homes.custom` | name, style, lighting, party, template.save, template.load, template.share, guestbook, doorbell.letin, doorbell.ignore | Property HouseCustom updates home details and visitor access. Sharing displays the returned code. |
| Business, `business` | list, mine, info, buy, rent, mortgage, collect, open, upgrade, launder, restock, hire, wage, fire | Business PhoneCall returns businesses or a single business. Changes refresh staff, till, stock and available actions. |
| Garage, `garage` | list, retrieve, store, deliver, insure, claim, release, upgrade | Garages PhoneCall returns vehicles, garages and parking lots. After changes the app reloads and reselects the car or garage. |

## Security model

- All money changes go through economy natives on the **server** only.
- RPC methods ignore client-side trust: amounts are parsed and capped, targets must exist, and you cannot transfer to yourself.
- Message bodies are trimmed, length-limited (512), and cannot target yourself.

## Tables (shared SQLite file)

| Table | Purpose |
|---|---|
| `phone_messages` | SMS between account keys |
| `phone_contacts` | Owner → peer labels |

Choose other table names carefully; there is no per-resource prefix ([OXMYSQL.md](OXMYSQL.md)).

## Local preview

From the repo root, after building the CLI:

```text
vimp nui --demo server/builtin/lisan-phone
```

This opens the HTML shell in the desktop NUI host. Callbacks still need the game client for full RPC flow.

## Optional ATM / world bank

Not included in this resource. Frameworks can add world interactions that call the same economy APIs; the phone bank app is sufficient for basic server setups.