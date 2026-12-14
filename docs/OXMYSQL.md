# oxmysql compatibility

VI:MP ships a built-in `oxmysql` resource (SQLite under `vimp_db`). It is started automatically before other resources so frameworks can depend on it.

## Setup

```cfg
set vimp_db "server.sqlite"
ensure my_framework
```

Relative paths resolve beside `server.cfg`, same as the [economy database](ECONOMY.md). Without `vimp_db`, every oxmysql call fails in its callback with `database disabled: set vimp_db in server.cfg` and the server keeps running.

## Lua usage

Use `@oxmysql/lib/MySQL.lua` in manifests, or call `exports.oxmysql:*` directly:

```lua
MySQL.query('SELECT * FROM users WHERE id = ?', { id }, function(rows, err)
    if err then return end
    print(rows[1].name)
end)

local row = MySQL.single.await('SELECT name FROM users WHERE id = ?', { id })
```

Supported methods: `query`, `single`, `scalar`, `insert`, `update`, `prepare`, `transaction`, `rawExecute`, each with callback and `.await` forms. `MySQL.Async.*` / `MySQL.Sync.*` aliases match oxmysql.

## Schema

All resources share **one** SQLite file. There is no per-resource table prefix; choose table names that do not collide (as on a single MySQL database). Economy tables (`accounts`, `ledger`, …) live in the same file when `vimp_db` is set.

## SQL dialect

Translated when cheap:

- Backticks to SQLite quoted identifiers
- `AUTO_INCREMENT` to `AUTOINCREMENT`
- `NOW()` to `datetime('now')`, `CURDATE()` to `date('now')`
- Simple `ON DUPLICATE KEY UPDATE` on `INSERT` to `ON CONFLICT … DO UPDATE` (single-table, no subqueries)

Not supported (use SQLite-native SQL instead):

- MySQL-specific types (`ENUM`, `SET`, `MEDIUMINT`, …)
- `REPLACE INTO`, `IGNORE`, `STRAIGHT_JOIN`, stored procedures
- Multi-column or partial `ON DUPLICATE KEY` forms that do not map cleanly
- `LOAD DATA`, `HANDLER`, replication, users/grants
- Separate connections or connection pools (one worker thread, FIFO queue)

Placeholders: `?`, `@name`, and `:name`.

## Threading

Queries run on the SQLite worker; callbacks and `.await` resume on later server ticks, like [economy](ECONOMY.md) money natives.