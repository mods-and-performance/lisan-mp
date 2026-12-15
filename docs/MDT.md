# Built-in police MDT (`lisan-mdt`)

The mobile data terminal is a built-in NUI for **on-duty police** at `server/builtin/lisan-mdt`. It depends on `lisan-jobs` and `oxmysql`.

```cfg
ensure lisan-jobs
ensure lisan-mdt
```

## Controls

| Input | Action |
|---|---|
| `F6` or `/mdt` | Open or close the MDT (server checks police + on duty) |
| `Esc` | Close |
| Arrow keys | Move selection in lists |
| Enter | Activate selected row |

The UI is keyboard- and controller-friendly: lists are focusable and respond to arrows and Enter.

## Features

### People

Search **online** players by name (partial match). Results show their current job (from `lisan-jobs`), plus **notes** and **warrants** stored in SQLite for their account key.

Officers can add notes (512 chars) and issue warrants (256 chars). All writes are validated server-side.

### BOLO board

Create BOLOs (title + body). Active BOLOs list on the MDT; selecting one closes it. New BOLOs toast every on-duty police officer (phone-style overlay).

### Dispatch feed

Recent calls are stored in `mdt_dispatch` and shown newest-first. Other resources post calls with the server export `PostDispatch(code, message, location?)`.

Store robberies from the heist system automatically post a `10-90` entry when a new robbery starts (`lisan:heist:robberyStarted` from `server/src/heist.rs`).

### Vehicles

Look a saved car up by plate (model, where it is, insurance, impound fee) and impound it with a fee and a reason. The
MDT forwards `vehicles.*` calls to `exports['lisan-garages']:PoliceCall` ([GARAGES.md](GARAGES.md)); without
`lisan-garages` the tab says vehicles are not available. `/impound [plate] [fee] [reason]` does the same from chat.

## Security

Every RPC checks `ValidateMdtAccess`: job name `police` and on duty. The NUI never bypasses these checks.

## Tables

| Table | Purpose |
|---|---|
| `mdt_notes` | Officer notes on a subject account |
| `mdt_warrants` | Warrants (active flag) |
| `mdt_bolos` | BOLOs (active flag) |
| `mdt_dispatch` | Dispatch log |

## Exports (server)

| Export | Purpose |
|---|---|
| `PostDispatch(code, message, location?)` | Append a call and notify on-duty police |
| `ValidateMdtAccess(playerId)` | Permission check (tests) |
| `HasActiveWarrant(account, cb)` | `cb(active, err)`: an active warrant on that account (police entry to properties, `docs/PROPERTY.md`) |

## Local preview

```text
vimp nui --demo server/builtin/lisan-mdt
```

RPC still requires the game client and a on-duty police character for full flow.