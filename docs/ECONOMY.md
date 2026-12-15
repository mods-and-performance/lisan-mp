# Server economy

Set `set vimp_db "economy.sqlite"` in server.cfg. Relative paths resolve beside that config.
The first nonempty set of cash records in heist.txt is imported in one transaction per database.
Keep the same database across restarts. The server continues to save stores and the police car
in heist.txt and preserves its legacy cash records. Removing vimp_db reverts to those old balances.
With no database, money natives report an error through their callback.

The account key is the install license or, for clients without a key, the name prefixed with
`name:`. Cash uses this key directly. Bank and dirty accounts prepend `bank:` and `dirty:`.
Balances use nonnegative signed 64-bit integers. The existing cash HUD saturates at 4,294,967,295.

## Robberies

Database mode requires a saved store and a server position inside it. Each location has $50,000
shared by all crews and both loot report formats. It refills ten minutes after the first withdrawal.
Till state lives in memory and resets on restart. Existing empty-report limits also apply.
Escaping robbers earn dirty money. Police earn cash capped at the amount confiscated.

## Administration

Grant individual ACE objects to an admin group with server.cfg commands such as
`add_ace group.admin command.balance allow`. Assign group membership through trusted identifiers.

| Private chat command | Required ACE |
|---|---|
| `/balance 12 bank` | `command.balance` |
| `/setbalance 12 cash 500` | `command.setbalance` |
| `/store Corner shop` | `command.store` |

Balance commands take an online server ID and a wallet (`cash`, `bank` or `dirty`).

## Server Lua

~~~lua
local function done(balance, err, duplicate)
    if err then print(err) return end
    print(balance, duplicate)
end

-- Independent examples. Reuse the same request ID only to retry the same write.
GetMoney(12, 'cash', done)
AddMoney(12, 'bank', 500, 'payroll-428', done)
RemoveMoney(12, 'cash', 20, 'fare-917', done)
TransferMoney(12, 14, 'bank', 70, 'invoice-263', done)
LaunderMoney(12, 100, 8000, 'wash-167', done)
~~~

Use positive integer amounts. Laundering credits the whole-number cash amount rounded down
at 1 to 10,000 basis points (8,000 means 80%). A zero return is rejected.
Player IDs resolve to identities when the native is called. Writes need a stable, nonblank
ID of at most 160 bytes, unique across all players and operations in the resource.
A committed ID skips subsequent writes and returns the current source wallet balance with
`duplicate=true`. For laundering the source wallet is dirty money. Failures return
`nil, error, false`. Retry a busy queue with the same ID. Chain dependent operations in
callbacks. SQLite runs on the worker and callbacks run during a later server tick.

### By account (offline players, businesses)

The functions above resolve an online player. These take an **account key** instead, so a script can charge or pay
someone who is away, or keep money of its own (lisan-business keeps a till under `business:<id>`):

~~~lua
local account = GetPlayerAccount(12)            -- the player's key (license, or name:<name>); nil if not online
GetAccountMoney(account, 'bank', done)
AddAccountMoney(account, 'bank', 500, 'rent-refund-17', done)
RemoveAccountMoney(account, 'bank', 1500, 'rent-week-3', done)
TransferAccountMoney(account, 'business:vb-club', 'cash', 70, 'tip-88', done)          -- same wallet both sides
MoveAccountMoney('business:vb-club', 'cash', account, 'bank', 900, 'wage-12-404', done) -- any wallet to any wallet
LaunderAccountMoney('business:vb-club', 1000, 8000, 'wash-9', done)                    -- its dirty -> its cash
~~~

Same rules as the player functions: positive whole amounts, a stable request id per write (committed ids return
`duplicate=true` without writing again), one SQLite transaction per call, the callback gets the **source** wallet's
balance. An account key is 1 to 128 bytes without control characters and may not start with `bank:` or `dirty:` (those
are wallet prefixes), else the callback gets `invalid account`. A move writes two ledger rows under one request id
(`move out`, `move in`); it cannot move to the very same wallet.
