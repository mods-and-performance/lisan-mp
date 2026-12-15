# Server-driven F2 action menu

Jordan asked for every player-facing command in the mod menu — no typing long chat lines. The **Actions** tab on the Leonida Deck (F2) shows rows the server pushes over blob kind **28** (`KIND_MENU`).

## Registering rows (server scripts)

`builtin/lisan-menu` registers most commands. Any resource may add rows:

```lua
exports.menu:Add({
  id = 'unique.id',
  category = 'Home',      -- Home | Vehicles | Business | Jobs | Crime | Social | Dev
  label = 'Enter house',
  command = '/property enter my_house',  -- or event = 'myResource:doThing'
  parent = '',            -- submenu parent id, or omit for top level
  hint = 'Optional help text',
  ace = 'command.admin',  -- optional ACE object
  dev = true,             -- only when dev=1 or ACE still passes
  local = true,           -- client runs command (dev probes in vimp.asi)
})
```

Dynamic rows per player:

```lua
exports.menu:SetPlayer(src, {
  { id = 'dyn.1', category = 'Home', label = 'Buy this door', command = '/property buy x', parent = 'home.props' },
})
exports.menu:InvalidateAll()  -- force resync (~1s tick also refreshes)
```

Host primitives (same names on `__host.menu`): `Add`, `Clear`, `SetPlayer`, `ClearPlayer`, `Invalidate`, `InvalidateAll`, `menu_sync` (request resync via `Out::MenuSync`).

## Wire protocol

| Direction | Byte 0 | Rest |
|-----------|--------|------|
| Client hello | *(empty body)* | Client supports menu sync |
| Server sync | `0` | UTF-8 JSON `{"v":1,"rows":[...]}` |
| Client pick | `1` | `u16` len + id UTF-8 |

Server executes picks (chat commands or `event:name` dispatches). `local=1` rows are filtered on the server but listed so the client runs them with `ui::sendChat`.

## Categories

**Home**, **Vehicles**, **Business**, **Jobs**, **Crime**, **Social**, **Dev** — cycle with Q/E while on the Actions tab. Submenus: Enter on a row with children; Left / Backspace goes up.

Code: `server/src/menu.rs`, `client/menu.h`, `client/menu_game.h`, `client/settings.h` (Actions tab).