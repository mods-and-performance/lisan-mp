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