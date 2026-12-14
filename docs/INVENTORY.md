# Inventory and garage keys

Use the same persistent SQLite file as the economy and garage. In server.cfg, for example,

```cfg
set vimp_db "economy.sqlite"
ensure lisan-inventory
```

The built-in resource supplies the interface and commands. The server exports work independently of that resource. Inventory requests fail through their callbacks if the database is disabled. No items are granted automatically.

## In game

Open with Tab or /inventory. Use Up and Down to select a row, Left and Right to switch lists, Enter or click to move one unit, and Escape to close. Stand behind an unlocked car you own and reopen to see its trunk. A move refreshes both lists. If you walk away, lock the car or change routing buckets, a stale screen cannot authorize another transfer.

Use the permanent car ID from `exports.vimp:ListVehicles(player)` in these commands.

| Command | Who can use it |
| --- | --- |
| `/givekeys <car> <player>` | Owner shares a spare with an online player |
| `/removekeys <car> <player>` | Owner revokes that spare |
| `/lock <car>` or `/unlock <car>` | Owner or spare holder within 10 m in the same bucket |

Ownership always grants keys. Spare keys are tied to accounts. With vimp_db configured, garage saves persist shared keys and lock state across restarts. Existing cars start unlocked with no spares on first migration. A spare authorizes door locks only. The built-in trunk interface remains owner-only.

## Server Lua

Call methods on `exports.vimp`. Each callback receives `(value, error)` asynchronously. Failure returns nil and a message. Successful writes return true, counts return integers, and predicates return booleans. In particular, false from CanCarry is a valid answer.

```lua
local inv = exports.vimp
inv:RegisterItem('water', 'Water', 500, true, function(ok, err)
    if not ok then print(err) end
end)

-- Call from trusted purchase logic with a stable unique order ID.
local function deliver(player, orderId)
    inv:AddItem(player, 'water', 2, 'order-' .. orderId, function(ok, err)
        if not ok then print(err) end
    end)
end
```

| Method | Meaning |
| --- | --- |
| `RegisterItem(name, label, grams, stackable, cb)` | Positive integer grams up to 100000. Re-registration can change the label. Weight and stacking must agree. |
| `AddItem(inv, item, count, requestId, cb)` | Credit stock |
| `RemoveItem(inv, item, count, requestId, cb)` | Debit stock |
| `GetItemCount(inv, item, cb)` | Total units |
| `CanCarry(inv, item, count, cb)` | Check available weight without reserving it |
| `MoveItem(from, to, item, count, requestId, cb)` | Transfer between distinct inventories |
| `GiveKeys(owner, car, player, cb)`, `RemoveKeys(owner, car, player, cb)` | Manage a spare |
| `HasKeys(player, car, cb)` | Check ownership or a spare |
| `SetVehicleLocked(player, car, locked, cb)` | Set a boolean door lock state |
| `OpenInventory(player, cb)` | Private view with optional car ID and item rows |
| `TrunkMove(player, car, direction, item, requestId, cb)` | Move one unit using deposit or withdraw and enforce trunk access |

Inventory references are online player numbers (30 kg), `trunk:42` (60 kg), `glovebox:42` (5 kg) or `stash:shop` (100 kg). Vehicle references require an existing garage record. The number is the permanent garage ID. Player numbers resolve to the economy account, with its name fallback for unlicensed players. Stashes are shared by name. Non-stackable units appear as separate rows. Storage counts identical units together and has no per-unit metadata.

Use a fresh nonblank request string of up to 96 bytes per logical write. IDs are scoped to the resource, with the player account included for UI transfers. Retry the same arguments and ID after an uncertain result. The SQLite worker commits the receipt, debit, capacity check and credit together. A matching retry succeeds once without repeating the change. A different payload using a committed ID fails. Failed writes leave no receipt.

Generic inventory methods are privileged server operations. Scripts must authorize access before using them, especially for stashes and gloveboxes. Never pass arbitrary client inventory names to those methods. The built-in events derive the player from source, validate the action, and use the narrower trunk path. Inventories stay out of replicated state bags.

## Verification and limits

Server tests exercise transaction rollback, weight, duplicate IDs, spare revocation, private event replies, lock replication, distance and bucket checks. The server uses the latest reported poses and estimates the trunk 2 m behind the vehicle center, allowing 2.5 m around that point. This is an approximation for different vehicle sizes. It cannot prove a physical position independently of client pose reports.

The owner receives garage blob 21 and observers receive node 13. A locked car adds a trailing byte to the 92-byte property block. Client property submissions still accept only the original block. The client calls the existing SET_VEHICLE_DOORS_LOCKED native with 2 for locked and 1 for unlocked. Observer anti-carjacking can still temporarily lock an otherwise unlocked occupied car. The server enforces inventory access independently of physical door behavior.

Check in game with two updated clients. Verify actual door entry on owner and observer copies, including stream-out and return, spare revocation and occupied cars. Check trunk alignment on different models, Tab interaction with the game controls, arrow/Enter navigation, mouse or pad cursor and focus release on Escape.
